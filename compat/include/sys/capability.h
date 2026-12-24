#ifndef COMPAT_SYS_CAPABILITY_H
#define COMPAT_SYS_CAPABILITY_H

#include <stdint.h>

#define _LINUX_CAPABILITY_VERSION 0x19980330

struct __user_cap_header_struct {
    uint32_t version;
    int pid;
};

struct __user_cap_data_struct {
    uint32_t effective;
    uint32_t permitted;
    uint32_t inheritable;
};

#ifdef __cplusplus
extern "C" {
#endif

int capset(struct __user_cap_header_struct *header, const struct __user_cap_data_struct *data);

#ifdef __cplusplus
}
#endif

#endif
