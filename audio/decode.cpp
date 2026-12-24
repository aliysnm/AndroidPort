#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <objbase.h>
#include <shlwapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

extern "C" {
#include "ivorbisfile.h"
}

#define MAX_BYTES (160u * 1024u * 1024u)

typedef struct SampleAccum {
    uint8_t *payload;
    size_t span;
    size_t loc;
} SampleAccum;

static int append_buf(SampleAccum *b, const void *payload, size_t span)
{
    if (b->span + span > MAX_BYTES)
        return 0;
    if (b->span + span > b->loc) {
        size_t loc = b->loc ? b->loc * 2 : 65536;
        uint8_t *newVal;
        while (loc < b->span + span)
            loc *= 2;
        newVal = (uint8_t *) realloc(b->payload, loc);
        if (!newVal)
            return 0;
        b->payload = newVal;
        b->loc = loc;
    }
    memcpy(b->payload + b->span, payload, span);
    b->span += span;
    return 1;
}

static AudioData *finish_decode(SampleAccum *b, uint32_t sampleRate, int channelCount)
{
    if (!b->span || !sampleRate || channelCount < 1) {
        free(b->payload);
        return NULL;
    }
    return audio_data_new((int16_t *) b->payload, (uint32_t) (b->span / (2u * channelCount)), sampleRate, channelCount);
}

static uint32_t read_u32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static AudioData *wav_decode(const uint8_t *payload, size_t span)
{
    size_t loc = 12;
    int fmt = 0, channelCount = 0, bit = 0;
    uint32_t sampleRate = 0;
    while (loc + 8 <= span) {
        uint32_t n = read_u32(payload + loc + 4);
        const uint8_t *p = payload + loc + 8;
        size_t remaining = span - loc - 8;
        if (n > remaining)
            n = (uint32_t) remaining;
        if (!memcmp(payload + loc, "fmt ", 4) && n >= 16) {
            fmt = p[0] | (p[1] << 8);
            channelCount = p[2] | (p[3] << 8);
            sampleRate = read_u32(p + 4);
            bit = p[14] | (p[15] << 8);
            if (fmt == 0xfffe && n >= 26)
                fmt = p[24] | (p[25] << 8);
        } else if (!memcmp(payload + loc, "data", 4)) {
            SampleAccum b = { NULL, 0, 0 };
            size_t elemCount, i;
            int rawBytes = bit / 8;
            if (channelCount < 1 || channelCount > 8 || !((fmt == 1 && rawBytes >= 1 && rawBytes <= 4) || (fmt == 3 && rawBytes == 4)))
                return NULL;
            elemCount = n / rawBytes;
            elemCount -= elemCount % channelCount;
            for (i = 0; i < elemCount; i++) {
                const uint8_t *o = p + i * rawBytes;
                int16_t val;
                if (fmt == 3) {
                    float f;
                    memcpy(&f, o, 4);
                    val = (int16_t) (f > 1 ? 32767 : (f < -1 ? -32768 : f * 32767));
                } else if (rawBytes == 1) {
                    val = (int16_t) ((o[0] - 128) << 8);
                } else {
                    val = (int16_t) (o[rawBytes - 2] | (o[rawBytes - 1] << 8));
                }
                if (!append_buf(&b, &val, 2))
                    break;
            }
            return finish_decode(&b, sampleRate, channelCount);
        }
        loc += 8 + n + (n & 1);
    }
    return NULL;
}

typedef struct MemReader {
    const uint8_t *payload;
    size_t span;
    size_t loc;
} MemReader;

static size_t mem_read(void *dest, size_t unit, size_t elemCount, void *srcRef)
{
    MemReader *m = (MemReader *) srcRef;
    size_t wanted = unit * elemCount;
    size_t remaining = m->span - m->loc;
    if (wanted > remaining)
        wanted = remaining;
    memcpy(dest, m->payload + m->loc, wanted);
    m->loc += wanted;
    return unit ? wanted / unit : 0;
}

static int mem_seek(void *srcRef, ogg_int64_t byteOffset, int whence)
{
    MemReader *m = (MemReader *) srcRef;
    ogg_int64_t newVal = whence == SEEK_SET ? byteOffset : (whence == SEEK_CUR ? (ogg_int64_t) m->loc + byteOffset : (ogg_int64_t) m->span + byteOffset);
    if (newVal < 0 || newVal > (ogg_int64_t) m->span)
        return -1;
    m->loc = (size_t) newVal;
    return 0;
}

static int mem_close(void *)
{
    return 0;
}

static long mem_tell(void *srcRef)
{
    return (long) ((MemReader *) srcRef)->loc;
}

static AudioData *ogg_decode(const uint8_t *payload, size_t span)
{
    MemReader m = { payload, span, 0 };
    ov_callbacks callbacks = { mem_read, mem_seek, mem_close, mem_tell };
    OggVorbis_File file_ops;
    SampleAccum b = { NULL, 0, 0 };
    vorbis_info *info;
    char chunk[8192];
    int section = 0, channelCount;
    uint32_t sampleRate;
    memset(&file_ops, 0, sizeof(file_ops));
    if (ov_open_callbacks(&m, &file_ops, NULL, 0, callbacks) < 0)
        return NULL;
    info = ov_info(&file_ops, -1);
    if (!info) {
        ov_clear(&file_ops);
        return NULL;
    }
    channelCount = info->channels;
    sampleRate = (uint32_t) info->rate;
    for (;;) {
        long n = ov_read(&file_ops, chunk, sizeof(chunk), &section);
        if (n == 0)
            break;
        if (n < 0)
            continue;
        if (!append_buf(&b, chunk, (size_t) n))
            break;
    }
    ov_clear(&file_ops);
    return finish_decode(&b, sampleRate, channelCount);
}

static BOOL CALLBACK mf_init(PINIT_ONCE, PVOID, PVOID *)
{
    return SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
}

static int mf_ready(void)
{
    static INIT_ONCE one = INIT_ONCE_STATIC_INIT;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    return InitOnceExecuteOnce(&one, mf_init, NULL, NULL);
}

static AudioData *decode_from_reader(IMFSourceReader *reader_thread)
{
    IMFMediaType *wanted = NULL, *actualType = NULL;
    SampleAccum b = { NULL, 0, 0 };
    UINT32 sampleRate = 0, channelCount = 0;
    const DWORD ioStream = (DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    int isOk = SUCCEEDED(MFCreateMediaType(&wanted))
        && SUCCEEDED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio))
        && SUCCEEDED(wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM))
        && SUCCEEDED(wanted->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16))
        && SUCCEEDED(reader_thread->SetCurrentMediaType(ioStream, NULL, wanted))
        && SUCCEEDED(reader_thread->GetCurrentMediaType(ioStream, &actualType))
        && SUCCEEDED(actualType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sampleRate))
        && SUCCEEDED(actualType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channelCount));
    while (isOk) {
        IMFSample *sample = NULL;
        IMFMediaBuffer *buf = NULL;
        DWORD flagSet = 0, n = 0;
        BYTE *p = NULL;
        if (FAILED(reader_thread->ReadSample(ioStream, 0, NULL, &flagSet, NULL, &sample)))
            break;
        if (sample && SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&p, NULL, &n))) {
            if (!append_buf(&b, p, n))
                isOk = 0;
            buf->Unlock();
        }
        if (buf)
            buf->Release();
        if (sample)
            sample->Release();
        if (flagSet & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))
            break;
    }
    if (wanted)
        wanted->Release();
    if (actualType)
        actualType->Release();
    return finish_decode(&b, sampleRate, (int) channelCount);
}

typedef HRESULT (WINAPI *CreateByteStreamFn)(IStream *, IMFByteStream **);

static AudioData *mf_decode(const uint8_t *payload, size_t span)
{
    IStream *ioStream;
    IMFByteStream *rawBytes = NULL;
    IMFSourceReader *reader_thread = NULL;
    AudioData *retVal = NULL;
    HMODULE mfplat = GetModuleHandleA("mfplat.dll");
    CreateByteStreamFn create_fn = mfplat ? (CreateByteStreamFn) (void *) GetProcAddress(mfplat, "MFCreateMFByteStreamOnStream") : NULL;
    if (!mf_ready() || !create_fn)
        return NULL;
    ioStream = SHCreateMemStream(payload, (UINT) span);
    if (!ioStream)
        return NULL;
    if (SUCCEEDED(create_fn(ioStream, &rawBytes))
        && SUCCEEDED(MFCreateSourceReaderFromByteStream(rawBytes, NULL, &reader_thread)))
        retVal = decode_from_reader(reader_thread);
    if (reader_thread)
        reader_thread->Release();
    if (rawBytes)
        rawBytes->Release();
    ioStream->Release();
    return retVal;
}

extern "C" AudioData *audio_decode(const uint8_t *payload, size_t span)
{
    if (!payload || span < 12)
        return NULL;
    if (!memcmp(payload, "RIFF", 4) && !memcmp(payload + 8, "WAVE", 4))
        return wav_decode(payload, span);
    if (!memcmp(payload, "OggS", 4))
        return ogg_decode(payload, span);
    return mf_decode(payload, span);
}

extern "C" AudioData *audio_decode_url(const char *addr)
{
    wchar_t wideViewport[2048];
    IMFSourceReader *reader_thread = NULL;
    AudioData *retVal = NULL;
    if (!mf_ready() || !MultiByteToWideChar(CP_UTF8, 0, addr, -1, wideViewport, 2048))
        return NULL;
    if (SUCCEEDED(MFCreateSourceReaderFromURL(wideViewport, NULL, &reader_thread))) {
        retVal = decode_from_reader(reader_thread);
        reader_thread->Release();
    }
    return retVal;
}
