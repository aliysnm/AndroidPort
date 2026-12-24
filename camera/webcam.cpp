#include <windows.h>
#include <process.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <string.h>
#include <stdlib.h>
#include "webcam.h"

struct Webcam {
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE arrived;
    HANDLE thread;
    HANDLE ready;
    volatile LONG stop;
    int index;
    int width;
    int height;
    int stride;
    uint32_t* pixels;
    unsigned sequence;
    bool failed;
};

namespace {

bool synthetic()
{
    return GetEnvironmentVariableW(L"ANDROIDPORT_FAKE_CAMERA", NULL, 0) > 0;
}

void generate(Webcam* camera)
{
    static const uint32_t bars[] = {
        0xffffffffu, 0xff00ffffu, 0xffffff00u, 0xff00ff00u, 0xffff00ffu, 0xff0000ffu, 0xffff0000u, 0xff000000u
    };
    EnterCriticalSection(&camera->lock);
    camera->width = 1280;
    camera->height = 720;
    camera->pixels = (uint32_t*) calloc(1280 * 720, 4);
    LeaveCriticalSection(&camera->lock);
    for (int tick = 0; camera->pixels && !camera->stop; tick++) {
        EnterCriticalSection(&camera->lock);
        for (int x = 0; x < camera->width; x++)
            camera->pixels[x] = bars[x * 8 / camera->width];
        for (int y = 1; y < camera->height; y++)
            memcpy(camera->pixels + (size_t) camera->width * y, camera->pixels, (size_t) camera->width * 4);
        for (int y = 601; y < camera->height; y++)
            for (int x = 0; x < 80 + (tick * 16) % 1200; x++)
                camera->pixels[(size_t) camera->width * y + x] = 0xff808080u;
        camera->sequence++;
        LeaveCriticalSection(&camera->lock);
        WakeAllConditionVariable(&camera->arrived);
        SetEvent(camera->ready);
        Sleep(33);
    }
}

template <class T> void release(T*& object)
{
    if (object) {
        object->Release();
        object = NULL;
    }
}

bool enumerate(IMFActivate*** devices, UINT32* count)
{
    IMFAttributes* attributes = NULL;
    if (FAILED(MFCreateAttributes(&attributes, 1)))
        return false;
    attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    HRESULT result = MFEnumDeviceSources(attributes, devices, count);
    release(attributes);
    return SUCCEEDED(result);
}

void free_devices(IMFActivate** devices, UINT32 count)
{
    for (UINT32 i = 0; i < count; i++)
        release(devices[i]);
    CoTaskMemFree(devices);
}

unsigned __stdcall count_thread(void* result)
{
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)))
        return 0;
    if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        IMFActivate** devices = NULL;
        UINT32 count = 0;
        if (enumerate(&devices, &count)) {
            *(int*) result = (int) count;
            free_devices(devices, count);
        }
        MFShutdown();
    }
    CoUninitialize();
    return 0;
}

bool request_format(IMFSourceReader* reader, int width, int height)
{
    IMFMediaType* type = NULL;
    if (FAILED(MFCreateMediaType(&type)))
        return false;
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (width > 0)
        MFSetAttributeSize(type, MF_MT_FRAME_SIZE, width, height);
    HRESULT result = reader->SetCurrentMediaType((DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, type);
    release(type);
    return SUCCEEDED(result);
}

bool read_format(IMFSourceReader* reader, Webcam* camera)
{
    IMFMediaType* type = NULL;
    if (FAILED(reader->GetCurrentMediaType((DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)))
        return false;
    UINT32 width = 0, height = 0;
    MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height);
    UINT32 stride = 0;
    if (FAILED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)))
        stride = width * 4;
    release(type);
    if (!width || !height || width > 4096 || height > 4096)
        return false;
    EnterCriticalSection(&camera->lock);
    if (!camera->pixels) {
        camera->pixels = (uint32_t*) calloc((size_t) width * height, 4);
        camera->width = (int) width;
        camera->height = (int) height;
    }
    camera->stride = (INT32) stride;
    bool allocated = camera->pixels != NULL && (int) width == camera->width && (int) height == camera->height;
    LeaveCriticalSection(&camera->lock);
    return allocated;
}

void copy_rows(Webcam* camera, const BYTE* first_row, LONG pitch)
{
    EnterCriticalSection(&camera->lock);
    for (int y = 0; y < camera->height; y++) {
        const uint32_t* source = (const uint32_t*) (first_row + (ptrdiff_t) pitch * y);
        uint32_t* target = camera->pixels + (size_t) camera->width * y;
        for (int x = 0; x < camera->width; x++) {
            uint32_t p = source[x];
            target[x] = 0xff000000u | (p & 0x0000ff00u) | ((p >> 16) & 0xffu) | ((p & 0xffu) << 16);
        }
    }
    camera->sequence++;
    LeaveCriticalSection(&camera->lock);
    WakeAllConditionVariable(&camera->arrived);
}

bool store_sample(Webcam* camera, IMFSample* sample)
{
    IMFMediaBuffer* buffer = NULL;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
        return false;
    bool stored = false;
    IMF2DBuffer* surface = NULL;
    BYTE* data = NULL;
    LONG pitch = 0;
    if (SUCCEEDED(buffer->QueryInterface(IID_IMF2DBuffer, (void**) &surface)) && SUCCEEDED(surface->Lock2D(&data, &pitch))) {
        copy_rows(camera, data, pitch);
        surface->Unlock2D();
        stored = true;
    } else {
        DWORD length = 0;
        if (SUCCEEDED(buffer->Lock(&data, NULL, &length))) {
            LONG row = camera->stride < 0 ? -camera->stride : camera->stride;
            if ((DWORD) row * camera->height <= length) {
                copy_rows(camera, camera->stride < 0 ? data + (size_t) row * (camera->height - 1) : data, camera->stride);
                stored = true;
            }
            buffer->Unlock();
        }
    }
    release(surface);
    release(buffer);
    return stored;
}

void capture(Webcam* camera)
{
    IMFActivate** devices = NULL;
    UINT32 count = 0;
    IMFMediaSource* source = NULL;
    IMFSourceReader* reader = NULL;
    IMFAttributes* options = NULL;
    int width = camera->width, height = camera->height;
    camera->width = camera->height = 0;

    if (enumerate(&devices, &count) && camera->index >= 0 && (UINT32) camera->index < count)
        devices[camera->index]->ActivateObject(IID_IMFMediaSource, (void**) &source);
    if (source && SUCCEEDED(MFCreateAttributes(&options, 1))) {
        options->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        MFCreateSourceReaderFromMediaSource(source, options, &reader);
    }

    if (reader && (request_format(reader, width, height) || request_format(reader, 0, 0)) && read_format(reader, camera)) {
        while (!camera->stop) {
            DWORD stream = 0, flags = 0;
            LONGLONG time = 0;
            IMFSample* sample = NULL;
            HRESULT result = reader->ReadSample((DWORD) MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream, &flags, &time, &sample);
            if (FAILED(result) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
                release(sample);
                break;
            }
            if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !read_format(reader, camera)) {
                release(sample);
                break;
            }
            if (sample && store_sample(camera, sample))
                SetEvent(camera->ready);
            release(sample);
        }
    }

    release(reader);
    release(options);
    if (source)
        source->Shutdown();
    release(source);
    if (devices)
        free_devices(devices, count);
}

unsigned __stdcall capture_thread(void* argument)
{
    Webcam* camera = (Webcam*) argument;
    if (synthetic()) {
        camera->width = camera->height = 0;
        generate(camera);
    } else if (SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
            capture(camera);
            MFShutdown();
        }
        CoUninitialize();
    }
    EnterCriticalSection(&camera->lock);
    camera->failed = true;
    LeaveCriticalSection(&camera->lock);
    WakeAllConditionVariable(&camera->arrived);
    SetEvent(camera->ready);
    return 0;
}

}

extern "C" int webcam_count(void)
{
    if (synthetic())
        return 1;
    int count = 0;
    HANDLE thread = (HANDLE) _beginthreadex(NULL, 0, count_thread, &count, 0, NULL);
    if (!thread)
        return 0;
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return count;
}

extern "C" Webcam* webcam_open(int index, int width, int height)
{
    Webcam* camera = (Webcam*) calloc(1, sizeof(Webcam));
    if (!camera)
        return NULL;
    InitializeCriticalSection(&camera->lock);
    InitializeConditionVariable(&camera->arrived);
    camera->index = index;
    camera->width = width;
    camera->height = height;
    camera->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    camera->thread = (HANDLE) _beginthreadex(NULL, 0, capture_thread, camera, 0, NULL);
    bool started = camera->thread && WaitForSingleObject(camera->ready, 10000) == WAIT_OBJECT_0;
    if (started) {
        EnterCriticalSection(&camera->lock);
        started = !camera->failed && camera->sequence > 0;
        LeaveCriticalSection(&camera->lock);
    }
    if (!started) {
        webcam_close(camera);
        return NULL;
    }
    return camera;
}

extern "C" int webcam_width(Webcam* camera)
{
    return camera->width;
}

extern "C" int webcam_height(Webcam* camera)
{
    return camera->height;
}

extern "C" int webcam_read(Webcam* camera, uint32_t* rgba, unsigned* sequence, int timeout_ms)
{
    int result = 0;
    EnterCriticalSection(&camera->lock);
    if (camera->sequence == *sequence && !camera->failed)
        SleepConditionVariableCS(&camera->arrived, &camera->lock, timeout_ms);
    if (camera->sequence != *sequence) {
        memcpy(rgba, camera->pixels, (size_t) camera->width * camera->height * 4);
        *sequence = camera->sequence;
        result = 1;
    } else if (camera->failed) {
        result = -1;
    }
    LeaveCriticalSection(&camera->lock);
    return result;
}

extern "C" void webcam_close(Webcam* camera)
{
    if (!camera)
        return;
    InterlockedExchange(&camera->stop, 1);
    if (camera->thread) {
        if (WaitForSingleObject(camera->thread, 5000) != WAIT_OBJECT_0)
            return;
        CloseHandle(camera->thread);
    }
    CloseHandle(camera->ready);
    DeleteCriticalSection(&camera->lock);
    free(camera->pixels);
    free(camera);
}
