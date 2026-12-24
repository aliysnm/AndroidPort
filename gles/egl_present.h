#ifndef EGL_PRESENT_H
#define EGL_PRESENT_H

#include <stddef.h>
#include <windows.h>
#include "android_window.h"

typedef struct {
    unsigned char *pixels;
    size_t capacity;
    long long last;
    HANDLE timer;
} EglPresent;

void egl_present(EglPresent *state, void *window, int width, int height);
void egl_present_free(EglPresent *state);

#endif
