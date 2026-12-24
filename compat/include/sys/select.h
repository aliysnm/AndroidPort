#ifndef COMPAT_SYS_SELECT_H
#define COMPAT_SYS_SELECT_H

#include <string.h>
#include <sys/time.h>

#define FD_SETSIZE 1024

typedef struct {
    unsigned long fds_bits[FD_SETSIZE / 32];
} fd_set;

#define FD_ZERO(set) memset((set), 0, sizeof(*(set)))
#define FD_SET(descriptor, set) ((set)->fds_bits[(descriptor) / 32] |= 1UL << ((descriptor) % 32))
#define FD_CLR(descriptor, set) ((set)->fds_bits[(descriptor) / 32] &= ~(1UL << ((descriptor) % 32)))
#define FD_ISSET(descriptor, set) (((set)->fds_bits[(descriptor) / 32] >> ((descriptor) % 32)) & 1)

#ifdef __cplusplus
extern "C" {
#endif

int select(int count, fd_set *readable, fd_set *writable, fd_set *failed, struct timeval *timeout);

#ifdef __cplusplus
}
#endif

#endif
