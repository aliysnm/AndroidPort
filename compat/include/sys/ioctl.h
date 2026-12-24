#ifndef COMPAT_SYS_IOCTL_H
#define COMPAT_SYS_IOCTL_H

#include <linux/ioctl.h>

#ifndef FIONREAD
#define FIONREAD 0x541B
#endif

#ifdef __cplusplus
extern "C" {
#endif

int ioctl(int descriptor, int request, ...);

#ifdef __cplusplus
}
#endif

#endif
