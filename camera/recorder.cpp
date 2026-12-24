#include <windows.h>
#include <mmsystem.h>
#include <process.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "recorder.h"

namespace {

const int AUDIO_RATE = 44100;
const int AUDIO_BUFFERS = 96;
const int AUDIO_BUFFER_FRAMES = 1024;

template <class T> void release(T*& object)
{
    if (object) {
        object->Release();
        object = NULL;
    }
}

struct Microphone {
    HWAVEIN device;
    WAVEHDR headers[AUDIO_BUFFERS];
    int16_t samples[AUDIO_BUFFERS][AUDIO_BUFFER_FRAMES];
    int next;
};

}

struct Recorder {
    CRITICAL_SECTION lock;
    HANDLE wake;
    HANDLE started;
    HANDLE thread;
    volatile LONG stop;
    volatile LONG amplitude;
    int width;
    int height;
    int fps;
    int bitrate;
    bool with_audio;
    bool ready;
    bool finalized;
    BYTE* pending;
    BYTE* scratch;
    bool has_pending;
    LONGLONG pending_time;
    LARGE_INTEGER frequency;
    LARGE_INTEGER origin;
    wchar_t path[MAX_PATH + 64];
};

namespace {

size_t frame_bytes(const Recorder* r)
{
    return (size_t) r->width * r->height * 3 / 2;
}

LONGLONG now(const Recorder* r)
{
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (LONGLONG) ((counter.QuadPart - r->origin.QuadPart) * 10000000.0 / r->frequency.QuadPart);
}

bool video_type(const Recorder* r, const GUID& subtype, IMFMediaType** type)
{
    if (FAILED(MFCreateMediaType(type)))
        return false;
    (*type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    (*type)->SetGUID(MF_MT_SUBTYPE, subtype);
    (*type)->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(*type, MF_MT_FRAME_SIZE, r->width, r->height);
    MFSetAttributeRatio(*type, MF_MT_FRAME_RATE, r->fps, 1);
    MFSetAttributeRatio(*type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    return true;
}

bool audio_type(const GUID& subtype, IMFMediaType** type)
{
    if (FAILED(MFCreateMediaType(type)))
        return false;
    (*type)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    (*type)->SetGUID(MF_MT_SUBTYPE, subtype);
    (*type)->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    (*type)->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, AUDIO_RATE);
    (*type)->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
    return true;
}

bool add_video(const Recorder* r, IMFSinkWriter* writer, DWORD* stream)
{
    IMFMediaType* output = NULL;
    IMFMediaType* input = NULL;
    bool added = video_type(r, MFVideoFormat_H264, &output)
        && SUCCEEDED(output->SetUINT32(MF_MT_AVG_BITRATE, r->bitrate))
        && SUCCEEDED(writer->AddStream(output, stream))
        && video_type(r, MFVideoFormat_NV12, &input)
        && SUCCEEDED(writer->SetInputMediaType(*stream, input, NULL));
    release(output);
    release(input);
    return added;
}

bool add_audio(IMFSinkWriter* writer, DWORD* stream)
{
    IMFMediaType* output = NULL;
    IMFMediaType* input = NULL;
    bool added = audio_type(MFAudioFormat_AAC, &output)
        && SUCCEEDED(output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 12000))
        && SUCCEEDED(writer->AddStream(output, stream))
        && audio_type(MFAudioFormat_PCM, &input)
        && SUCCEEDED(input->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 2))
        && SUCCEEDED(input->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, AUDIO_RATE * 2))
        && SUCCEEDED(writer->SetInputMediaType(*stream, input, NULL));
    release(output);
    release(input);
    return added;
}

bool write_sample(IMFSinkWriter* writer, DWORD stream, const void* data, DWORD size, LONGLONG time, LONGLONG duration)
{
    IMFMediaBuffer* buffer = NULL;
    IMFSample* sample = NULL;
    BYTE* target = NULL;
    bool written = false;
    if (SUCCEEDED(MFCreateMemoryBuffer(size, &buffer)) && SUCCEEDED(buffer->Lock(&target, NULL, NULL))) {
        memcpy(target, data, size);
        buffer->Unlock();
        buffer->SetCurrentLength(size);
        if (SUCCEEDED(MFCreateSample(&sample))) {
            sample->AddBuffer(buffer);
            sample->SetSampleTime(time);
            sample->SetSampleDuration(duration);
            written = SUCCEEDED(writer->WriteSample(stream, sample));
        }
    }
    release(sample);
    release(buffer);
    return written;
}

bool open_microphone(Microphone* microphone, HANDLE wake)
{
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = AUDIO_RATE;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = AUDIO_RATE * 2;
    if (waveInOpen(&microphone->device, WAVE_MAPPER, &format, (DWORD_PTR) wake, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
        return false;
    for (int i = 0; i < AUDIO_BUFFERS; i++) {
        WAVEHDR* header = &microphone->headers[i];
        header->lpData = (LPSTR) microphone->samples[i];
        header->dwBufferLength = AUDIO_BUFFER_FRAMES * 2;
        waveInPrepareHeader(microphone->device, header, sizeof(*header));
        waveInAddBuffer(microphone->device, header, sizeof(*header));
    }
    return true;
}

void drain_microphone(Recorder* r, Microphone* microphone, IMFSinkWriter* writer, DWORD stream, LONGLONG* frames, bool requeue)
{
    for (;;) {
        WAVEHDR* header = &microphone->headers[microphone->next];
        if (!(header->dwFlags & WHDR_DONE))
            return;
        DWORD count = header->dwBytesRecorded / 2;
        if (count) {
            const int16_t* samples = (const int16_t*) header->lpData;
            LONG peak = 0;
            for (DWORD i = 0; i < count; i++) {
                LONG value = samples[i] < 0 ? -(LONG) samples[i] : samples[i];
                if (value > peak)
                    peak = value;
            }
            if (peak > r->amplitude)
                InterlockedExchange(&r->amplitude, peak);
            LONGLONG time = *frames * 10000000 / AUDIO_RATE;
            *frames += count;
            write_sample(writer, stream, samples, count * 2, time, *frames * 10000000 / AUDIO_RATE - time);
        }
        header->dwFlags &= ~WHDR_DONE;
        header->dwBytesRecorded = 0;
        if (requeue)
            waveInAddBuffer(microphone->device, header, sizeof(*header));
        microphone->next = (microphone->next + 1) % AUDIO_BUFFERS;
    }
}

void record(Recorder* r)
{
    IMFAttributes* attributes = NULL;
    IMFSinkWriter* writer = NULL;
    DWORD video = 0, audio = 0;
    Microphone* microphone = r->with_audio ? (Microphone*) calloc(1, sizeof(Microphone)) : NULL;
    if (microphone && !open_microphone(microphone, r->wake)) {
        free(microphone);
        microphone = NULL;
    }
    if (SUCCEEDED(MFCreateAttributes(&attributes, 1))) {
        attributes->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        MFCreateSinkWriterFromURL(r->path, NULL, attributes, &writer);
    }
    bool pictures = r->width != 0;
    r->ready = writer && (pictures || microphone) && (!pictures || add_video(r, writer, &video))
        && (!microphone || add_audio(writer, &audio)) && SUCCEEDED(writer->BeginWriting());
    QueryPerformanceFrequency(&r->frequency);
    QueryPerformanceCounter(&r->origin);
    if (r->ready && microphone)
        waveInStart(microphone->device);
    SetEvent(r->started);

    BYTE* frame = (BYTE*) malloc(frame_bytes(r) + 1);
    LONGLONG audio_frames = 0, last_video = -1;
    bool video_written = false;
    while (r->ready && frame) {
        bool stopping = r->stop != 0;
        if (!stopping)
            WaitForSingleObject(r->wake, 20);
        if (microphone)
            drain_microphone(r, microphone, writer, audio, &audio_frames, true);
        EnterCriticalSection(&r->lock);
        bool available = r->has_pending;
        LONGLONG time = r->pending_time;
        if (available) {
            memcpy(frame, r->pending, frame_bytes(r));
            r->has_pending = false;
        }
        LeaveCriticalSection(&r->lock);
        if (available) {
            if (time <= last_video)
                time = last_video + 1;
            last_video = time;
            if (write_sample(writer, video, frame, (DWORD) frame_bytes(r), time, 10000000 / r->fps))
                video_written = true;
        }
        if (stopping)
            break;
    }
    free(frame);
    if (microphone) {
        waveInReset(microphone->device);
        if (r->ready)
            drain_microphone(r, microphone, writer, audio, &audio_frames, false);
        for (int i = 0; i < AUDIO_BUFFERS; i++)
            waveInUnprepareHeader(microphone->device, &microphone->headers[i], sizeof(WAVEHDR));
        waveInClose(microphone->device);
        free(microphone);
    }
    r->finalized = r->ready && (pictures ? video_written : audio_frames > 0) && SUCCEEDED(writer->Finalize());
    release(writer);
    release(attributes);
}

unsigned __stdcall record_thread(void* argument)
{
    Recorder* r = (Recorder*) argument;
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
            record(r);
            MFShutdown();
        }
        CoUninitialize();
    }
    SetEvent(r->started);
    return 0;
}

void destroy(Recorder* r)
{
    DeleteFileW(r->path);
    CloseHandle(r->wake);
    CloseHandle(r->started);
    DeleteCriticalSection(&r->lock);
    free(r->pending);
    free(r->scratch);
    free(r);
}

void convert_luma(const uint32_t* __restrict pixels, BYTE* __restrict luma, int count)
{
    for (int x = 0; x < count; x++) {
        uint32_t p = pixels[x];
        luma[x] = (BYTE) (((66 * (p & 0xff) + 129 * ((p >> 8) & 0xff) + 25 * ((p >> 16) & 0xff) + 128) >> 8) + 16);
    }
}

void convert_chroma(const uint32_t* __restrict pixels, BYTE* __restrict chroma, int count)
{
    for (int x = 0; x < count; x += 2) {
        int red = pixels[x] & 0xff, green = (pixels[x] >> 8) & 0xff, blue = (pixels[x] >> 16) & 0xff;
        chroma[x] = (BYTE) (((-38 * red - 74 * green + 112 * blue + 128) >> 8) + 128);
        chroma[x + 1] = (BYTE) (((112 * red - 94 * green - 18 * blue + 128) >> 8) + 128);
    }
}

}

extern "C" Recorder* recorder_start(int width, int height, int fps, int video_bitrate, int with_audio)
{
    static volatile LONG serial;
    bool audio_only = !width && !height && with_audio;
    if (!audio_only && (width < 32 || height < 32 || width > 1920 || height > 1920 || fps < 1))
        return NULL;
    Recorder* r = (Recorder*) calloc(1, sizeof(Recorder));
    if (!r)
        return NULL;
    r->width = width & ~1;
    r->height = height & ~1;
    r->fps = fps > 60 ? 60 : fps;
    r->bitrate = video_bitrate < 200000 ? 200000 : video_bitrate > 12000000 ? 12000000 : video_bitrate;
    r->with_audio = with_audio != 0;
    wchar_t folder[MAX_PATH + 1];
    DWORD length = GetTempPathW(MAX_PATH, folder);
    if (!length || length > MAX_PATH) {
        free(r);
        return NULL;
    }
    swprintf(r->path, MAX_PATH + 64, L"%lsandroidport-rec-%lu-%ld.mp4", folder, GetCurrentProcessId(), InterlockedIncrement(&serial));
    InitializeCriticalSection(&r->lock);
    r->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    r->started = CreateEventW(NULL, TRUE, FALSE, NULL);
    r->pending = (BYTE*) malloc(frame_bytes(r) + 1);
    r->scratch = (BYTE*) malloc(frame_bytes(r) + 1);
    if (r->wake && r->started && r->pending && r->scratch)
        r->thread = (HANDLE) _beginthreadex(NULL, 0, record_thread, r, 0, NULL);
    if (!r->thread) {
        destroy(r);
        return NULL;
    }
    WaitForSingleObject(r->started, 15000);
    if (!r->ready) {
        recorder_stop(r, NULL, NULL);
        return NULL;
    }
    return r;
}

extern "C" void recorder_frame(Recorder* r, const uint32_t* rgba, int width, int height)
{
    if (!r->width)
        return;
    int crop_width = width, crop_height = height, left = 0, top = 0;
    if ((long long) width * r->height > (long long) height * r->width) {
        crop_width = (int) ((long long) height * r->width / r->height);
        left = (width - crop_width) / 2;
    } else {
        crop_height = (int) ((long long) width * r->height / r->width);
        top = (height - crop_height) / 2;
    }
    uint32_t row[1920];
    int columns[1920];
    bool direct = crop_width == r->width;
    for (int x = 0; x < r->width; x++)
        columns[x] = left + (int) ((long long) x * crop_width / r->width);
    BYTE* luma = r->scratch;
    BYTE* chroma = r->scratch + (size_t) r->width * r->height;
    for (int y = 0; y < r->height; y++) {
        const uint32_t* source = rgba + (size_t) (top + y * crop_height / r->height) * width;
        const uint32_t* pixels = source + left;
        if (!direct) {
            for (int x = 0; x < r->width; x++)
                row[x] = source[columns[x]];
            pixels = row;
        }
        convert_luma(pixels, luma + (size_t) y * r->width, r->width);
        if (!(y & 1))
            convert_chroma(pixels, chroma + (size_t) (y / 2) * r->width, r->width);
    }
    EnterCriticalSection(&r->lock);
    BYTE* swap = r->pending;
    r->pending = r->scratch;
    r->scratch = swap;
    r->has_pending = true;
    r->pending_time = now(r);
    LeaveCriticalSection(&r->lock);
    SetEvent(r->wake);
}

extern "C" int recorder_amplitude(Recorder* r)
{
    return (int) InterlockedExchange(&r->amplitude, 0);
}

extern "C" long long recorder_elapsed_ms(Recorder* r)
{
    return now(r) / 10000;
}

extern "C" int recorder_stop(Recorder* r, RecorderSink sink, void* context)
{
    if (!r)
        return 0;
    InterlockedExchange(&r->stop, 1);
    SetEvent(r->wake);
    if (WaitForSingleObject(r->thread, 30000) != WAIT_OBJECT_0)
        return 0;
    CloseHandle(r->thread);
    int delivered = 0;
    if (r->finalized && sink) {
        HANDLE file = CreateFileW(r->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            BYTE chunk[65536];
            DWORD read = 0;
            delivered = 1;
            while (ReadFile(file, chunk, sizeof(chunk), &read, NULL) && read) {
                if (!sink(context, chunk, read)) {
                    delivered = 0;
                    break;
                }
            }
            CloseHandle(file);
        }
    }
    destroy(r);
    return delivered;
}
