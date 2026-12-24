#include <system/window.h>
#include <android/native_window.h>
#include "android_window.h"

int android_window_valid(void *window)
{
    ANativeWindow *target = (ANativeWindow *) window;
    return target && target->common.magic == ANDROID_NATIVE_WINDOW_MAGIC;
}

int android_window_size(void *window, int *width, int *height)
{
    ANativeWindow *target = (ANativeWindow *) window;
    if (!android_window_valid(window))
        return 0;
    if (target->query(target, NATIVE_WINDOW_WIDTH, width) || target->query(target, NATIVE_WINDOW_HEIGHT, height))
        return 0;
    return *width > 0 && *height > 0;
}

void android_window_acquire(void *window)
{
    ANativeWindow *target = (ANativeWindow *) window;
    if (android_window_valid(window))
        target->common.incRef(&target->common);
}

void android_window_release(void *window)
{
    ANativeWindow *target = (ANativeWindow *) window;
    if (!android_window_valid(window))
        return;
    native_window_api_disconnect(target, NATIVE_WINDOW_API_CPU);
    target->common.decRef(&target->common);
}

int android_window_lock(void *window, AndroidPixels *pixels)
{
    ANativeWindow *target = (ANativeWindow *) window;
    ANativeWindow_Buffer buffer;
    if (!android_window_valid(window) || target->perform(target, NATIVE_WINDOW_LOCK, &buffer, (void *) 0))
        return 0;
    pixels->bits = buffer.bits;
    pixels->width = buffer.width;
    pixels->height = buffer.height;
    pixels->stride = buffer.stride;
    pixels->format = buffer.format;
    return 1;
}

void android_window_post(void *window)
{
    ANativeWindow *target = (ANativeWindow *) window;
    target->perform(target, NATIVE_WINDOW_UNLOCK_AND_POST);
}
