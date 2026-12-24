#ifndef BOOT_ANIMATION_H
#define BOOT_ANIMATION_H

#include "gpu.h"

#define BOOT_ANIMATION_BACKGROUND 0xfffffff2u
#define BOOT_ANIMATION_FRAME 0xfffffff3u

#ifdef __cplusplus
extern "C" {
#endif

int boot_animation_load(const char *image_root);
int boot_animation_frame(int width, int height, double seconds, GpuLayer *layers);
int boot_animation_busy(double seconds);
double boot_animation_fps(void);

#ifdef __cplusplus
}
#endif

#endif
