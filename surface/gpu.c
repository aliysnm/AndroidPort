#include "gpu.h"

int gpu_start(void *window)
{
    (void) window;
    return 0;
}

int gpu_begin(int logical_width, int logical_height, int client_width, int client_height)
{
    (void) logical_width;
    (void) logical_height;
    (void) client_width;
    (void) client_height;
    return 0;
}

void gpu_draw(const GpuLayer *layer)
{
    (void) layer;
}

void gpu_dim(float alpha)
{
    (void) alpha;
}

void gpu_end(const char *snapshot_path)
{
    (void) snapshot_path;
}

void gpu_forget(uint32_t layer)
{
    (void) layer;
}
