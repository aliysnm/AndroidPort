#ifndef COMPAT_SYS_CAPABILITY_H
#define COMPAT_SYS_CAPABILITY_H

#include <stdint.h>
#include <linux/capability.h>

#ifndef _LINUX_CAPABILITY_VERSION
#define _LINUX_CAPABILITY_VERSION 0x19980330
#endif

#ifdef __cplusplus
extern "C" {
#endif

int capset(cap_user_header_t header, const cap_user_data_t data);

#ifdef __cplusplus
}
#endif

#endif
