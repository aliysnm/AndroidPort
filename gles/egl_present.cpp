#include <GL/gl.h>
#include <GL/glx.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "egl_present.h"

#define PRESENT_FRAMEBUFFER 0x8D40
#define PRESENT_FRAMEBUFFER_BINDING 0x8CA6
#define PRESENT_BGRA 0x80E1
#define PRESENT_SHORT_565 0x8363
#define FRAMES_PER_SECOND 60

typedef void (*BindFramebuffer)(GLenum, GLuint);

static BindFramebuffer bind_framebuffer(void)
{
    BindFramebuffer call = (BindFramebuffer) glXGetProcAddress((const GLubyte *) "glBindFramebuffer");
    return call ? call : (BindFramebuffer) glXGetProcAddress((const GLubyte *) "glBindFramebufferEXT");
}

static long long now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void pace(EglPresent *state)
{
    long long now = now_ns();
    long long period = 1000000000LL / FRAMES_PER_SECOND;
    long long target = state->last + period;
    if (state->last && target > now) {
        struct timespec ts;
        ts.tv_sec = (time_t) (target / 1000000000LL);
        ts.tv_nsec = (long) (target % 1000000000LL);
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
        now = now_ns();
    }
    state->last = now;
}

void egl_present(EglPresent *state, void *window, int width, int height)
{
    AndroidPixels target;
    BindFramebuffer bind = bind_framebuffer();
    GLint framebuffer = 0, alignment = 4;
    GLenum format = GL_RGBA, type = GL_UNSIGNED_BYTE;
    size_t bytes = 4, row, needed;
    int y, rows;
    pace(state);
    if (!android_window_lock(window, &target))
        return;
    if (target.format == 4) {
        format = GL_RGB;
        type = PRESENT_SHORT_565;
        bytes = 2;
    } else if (target.format == 3) {
        format = GL_RGB;
        bytes = 3;
    } else if (target.format == 5) {
        format = PRESENT_BGRA;
    }
    row = (size_t) width * bytes;
    needed = row * (size_t) height;
    if (needed > state->capacity) {
        free(state->pixels);
        state->pixels = (unsigned char *) malloc(needed);
        state->capacity = state->pixels ? needed : 0;
    }
    if (state->pixels) {
        if (bind) {
            glGetIntegerv(PRESENT_FRAMEBUFFER_BINDING, &framebuffer);
            if (framebuffer)
                bind(PRESENT_FRAMEBUFFER, 0);
        }
        glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, format, type, state->pixels);
        glPixelStorei(GL_PACK_ALIGNMENT, alignment);
        if (framebuffer)
            bind(PRESENT_FRAMEBUFFER, (GLuint) framebuffer);
        rows = height < target.height ? height : target.height;
        for (y = 0; y < rows; y++) {
            size_t length = (size_t) (width < target.width ? width : target.width) * bytes;
            memcpy((unsigned char *) target.bits + (size_t) y * target.stride * bytes,
                   state->pixels + (size_t) (height - 1 - y) * row, length);
        }
    }
    android_window_post(window);
}

void egl_present_free(EglPresent *state)
{
    free(state->pixels);
    memset(state, 0, sizeof(*state));
}
