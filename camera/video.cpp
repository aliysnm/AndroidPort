#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "video.h"

struct Video {
    IMFSourceReader* reader;
    uint32_t* pixels;
    int width;
    int height;
    int stride;
    long long duration;
    wchar_t path[MAX_PATH + 64];
};

namespace {

const DWORD FIRST_VIDEO = (DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM;

template <class T> void release(T*& object)
{
    if (object) {
        object->Release();
        object = NULL;
    }
}

BOOL CALLBACK start_media_foundation(PINIT_ONCE, PVOID, PVOID*)
{
    return SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
}

bool media_ready()
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    return InitOnceExecuteOnce(&once, start_media_foundation, NULL, NULL) != 0;
}

bool read_format(Video* v)
{
    IMFMediaType* type = NULL;
    if (FAILED(v->reader->GetCurrentMediaType(FIRST_VIDEO, &type)))
        return false;
    UINT32 width = 0, height = 0, stride = 0;
    MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height);
    if (FAILED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)))
        stride = width * 4;
    MFVideoArea area;
    if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*) &area, sizeof(area), NULL))
        && area.Area.cx > 0 && area.Area.cy > 0 && (UINT32) area.Area.cx <= width && (UINT32) area.Area.cy <= height) {
        width = area.Area.cx;
        height = area.Area.cy;
    }
    release(type);
    if (!width || !height || width > 4096 || height > 4096)
        return false;
    if ((int) width != v->width || (int) height != v->height) {
        uint32_t* pixels = (uint32_t*) realloc(v->pixels, (size_t) width * height * 4);
        if (!pixels)
            return false;
        memset(pixels, 0, (size_t) width * height * 4);
        v->pixels = pixels;
        v->width = (int) width;
        v->height = (int) height;
    }
    v->stride = (INT32) stride;
    return true;
}

void copy_rows(Video* v, const BYTE* first_row, LONG pitch)
{
    for (int y = 0; y < v->height; y++) {
        const uint32_t* source = (const uint32_t*) (first_row + (ptrdiff_t) pitch * y);
        uint32_t* target = v->pixels + (size_t) v->width * y;
        for (int x = 0; x < v->width; x++) {
            uint32_t p = source[x];
            target[x] = 0xff000000u | (p & 0x0000ff00u) | ((p >> 16) & 0xffu) | ((p & 0xffu) << 16);
        }
    }
}

bool store_sample(Video* v, IMFSample* sample)
{
    IMFMediaBuffer* buffer = NULL;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
        return false;
    bool stored = false;
    IMF2DBuffer* surface = NULL;
    BYTE* data = NULL;
    LONG pitch = 0;
    if (SUCCEEDED(buffer->QueryInterface(IID_IMF2DBuffer, (void**) &surface)) && SUCCEEDED(surface->Lock2D(&data, &pitch))) {
        copy_rows(v, data, pitch);
        surface->Unlock2D();
        stored = true;
    } else {
        DWORD length = 0;
        if (SUCCEEDED(buffer->Lock(&data, NULL, &length))) {
            LONG row = v->stride < 0 ? -v->stride : v->stride;
            if ((DWORD) row * v->height <= length) {
                copy_rows(v, v->stride < 0 ? data + (size_t) row * (v->height - 1) : data, v->stride);
                stored = true;
            }
            buffer->Unlock();
        }
    }
    release(surface);
    release(buffer);
    return stored;
}

bool write_temporary(Video* v, const void* data, size_t size)
{
    static volatile LONG serial;
    wchar_t folder[MAX_PATH + 1];
    DWORD length = GetTempPathW(MAX_PATH, folder);
    if (!length || length > MAX_PATH)
        return false;
    swprintf(v->path, MAX_PATH + 64, L"%lsandroidport-video-%lu-%ld.mp4", folder, GetCurrentProcessId(), InterlockedIncrement(&serial));
    HANDLE file = CreateFileW(v->path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    bool complete = WriteFile(file, data, (DWORD) size, &written, NULL) && written == size;
    CloseHandle(file);
    return complete;
}

}

extern "C" Video* video_open(const void* data, size_t size)
{
    if (!data || size < 32 || !media_ready())
        return NULL;
    Video* v = (Video*) calloc(1, sizeof(Video));
    if (!v)
        return NULL;
    IMFAttributes* options = NULL;
    IMFMediaType* type = NULL;
    bool opened = write_temporary(v, data, size) && SUCCEEDED(MFCreateAttributes(&options, 1))
        && SUCCEEDED(options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE))
        && SUCCEEDED(MFCreateSourceReaderFromURL(v->path, options, &v->reader))
        && SUCCEEDED(v->reader->SetStreamSelection((DWORD) MF_SOURCE_READER_ALL_STREAMS, FALSE))
        && SUCCEEDED(v->reader->SetStreamSelection(FIRST_VIDEO, TRUE))
        && SUCCEEDED(MFCreateMediaType(&type))
        && SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video))
        && SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32))
        && SUCCEEDED(v->reader->SetCurrentMediaType(FIRST_VIDEO, NULL, type))
        && read_format(v);
    release(type);
    release(options);
    if (!opened) {
        video_close(v);
        return NULL;
    }
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(v->reader->GetPresentationAttribute((DWORD) MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &value)) && value.vt == VT_UI8)
        v->duration = (long long) (value.uhVal.QuadPart / 10000);
    PropVariantClear(&value);
    return v;
}

extern "C" int video_width(const Video* v)
{
    return v->width;
}

extern "C" int video_height(const Video* v)
{
    return v->height;
}

extern "C" long long video_duration_ms(const Video* v)
{
    return v->duration;
}

extern "C" const uint32_t* video_pixels(const Video* v)
{
    return v->pixels;
}

extern "C" int video_next(Video* v, long long* time_ms)
{
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (int attempt = 0; attempt < 64; attempt++) {
        DWORD stream = 0, flags = 0;
        LONGLONG time = 0;
        IMFSample* sample = NULL;
        HRESULT result = v->reader->ReadSample(FIRST_VIDEO, 0, &stream, &flags, &time, &sample);
        if (FAILED(result) || (flags & MF_SOURCE_READERF_ERROR)) {
            release(sample);
            return 0;
        }
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !read_format(v)) {
            release(sample);
            return 0;
        }
        if (sample) {
            bool stored = store_sample(v, sample);
            release(sample);
            if (!stored)
                return 0;
            *time_ms = time / 10000;
            return 1;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            return 0;
    }
    return 0;
}

extern "C" void video_seek(Video* v, long long time_ms)
{
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    PROPVARIANT position;
    PropVariantInit(&position);
    position.vt = VT_I8;
    position.hVal.QuadPart = (time_ms < 0 ? 0 : time_ms) * 10000;
    v->reader->SetCurrentPosition(GUID_NULL, position);
}

extern "C" void video_close(Video* v)
{
    if (!v)
        return;
    release(v->reader);
    if (v->path[0])
        DeleteFileW(v->path);
    free(v->pixels);
    free(v);
}
