#ifndef GPU_H
#define GPU_H

#include <stdint.h>
#include <windows.h>

#define GPU_FORMAT_RGBA 1
#define GPU_FORMAT_RGBX 2
#define GPU_FORMAT_RGB888 3
#define GPU_FORMAT_RGB565 4
#define GPU_FORMAT_BGRA 5

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t layer;
    const void *pixels;
    int width;
    int height;
    int stride;
    int format;
    int changed;
    float left;
    float top;
    float right;
    float bottom;
    float u0;
    float v0;
    float u1;
    float v1;
    float alpha;
    int opaque;
} GpuLayer;

int gpu_start(HWND window);
int gpu_begin(int logical_width, int logical_height, int client_width, int client_height);
void gpu_draw(const GpuLayer *layer);
void gpu_dim(float alpha);
void gpu_end(const char *snapshot_path);
void gpu_forget(uint32_t layer);

#ifdef __cplusplus
}
#endif

#endif
