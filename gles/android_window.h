#ifndef ANDROID_WINDOW_H
#define ANDROID_WINDOW_H

typedef struct {
    void *bits;
    int width;
    int height;
    int stride;
    int format;
} AndroidPixels;

#ifdef __cplusplus
extern "C" {
#endif

int android_window_valid(void *window);
int android_window_size(void *window, int *width, int *height);
void android_window_acquire(void *window);
void android_window_release(void *window);
int android_window_lock(void *window, AndroidPixels *pixels);
void android_window_post(void *window);

#ifdef __cplusplus
}
#endif

#endif
