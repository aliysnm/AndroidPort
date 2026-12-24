#ifndef COMPAT_BINDER_PROTOCOL_H
#define COMPAT_BINDER_PROTOCOL_H

#include <stdint.h>

#define CB_PIPE_NAME "\\\\.\\pipe\\compat-binder"
#define CB_MAP_SIZE (1024 * 1024 - 8192)
#define CB_MAX_FDS 64

enum {
    CB_HELLO = 1,
    CB_MAX_THREADS,
    CB_SET_CONTEXT_MGR,
    CB_THREAD_EXIT,
    CB_FLUSH,
    CB_WRITE_READ
};

struct cb_request {
    uint32_t kind;
    uint32_t arg;
    uint32_t val;
    uint32_t uid;
    uint32_t map_base;
    uint32_t map_size;
    uint32_t fd_count;
};

struct ub_fd {
    int32_t fd;
    uint32_t winHandle;
};

struct cb_reply {
    int32_t retVal;
};

#endif
