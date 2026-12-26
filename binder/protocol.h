#ifndef COMPAT_BINDER_PROTOCOL_H
#define COMPAT_BINDER_PROTOCOL_H

#include <stdint.h>

#define CB_MAP_SIZE (1024 * 1024 - 8192)
#define CB_MAX_FDS 64

enum {
    CB_HELLO = 1,
    CB_SET_MAP,
    CB_MAX_THREADS,
    CB_SET_CONTEXT_MGR,
    CB_THREAD_EXIT,
    CB_FLUSH,
    CB_WRITE_READ
};

struct cb_request {
    uint32_t kind;
    uint32_t val;
    uint32_t uid;
    uint32_t map_base;
    uint32_t map_size;
    uint32_t write_len;
    uint32_t read_cap;
    uint32_t payload_len;
    uint32_t fd_count;
};

struct ub_fd {
    int32_t fd;
};

struct cb_reply {
    int32_t retVal;
    uint32_t write_consumed;
    uint32_t read_len;
    uint32_t fd_count;
};

#endif
