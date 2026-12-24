#ifndef BOOT_LOGO_H
#define BOOT_LOGO_H

#include "gpu.h"

#define BOOT_LOGO_LAYERS 3
#define BOOT_LOGO_SHINE 0xfffffff0u
#define BOOT_LOGO_MASK 0xfffffff1u

#ifdef __cplusplus
extern "C" {
#endif

int boot_logo_load(const char *image_root);
int boot_logo_frame(int width, int height, double seconds, GpuLayer *layers);
int boot_logo_busy(double seconds);
double boot_logo_fps(void);

#ifdef __cplusplus
}
#endif

#endif
