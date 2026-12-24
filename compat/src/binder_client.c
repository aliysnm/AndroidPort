#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <string.h>
#include <linux/binder.h>
#include "../../binder/protocol.h"
#include "net_internal.h"

unsigned int getuid(void);

static int binder_file = -1;
static void *field;
static uint32_t map_size;
static uint32_t max_threads;
static DWORD tlsSlot = TLS_OUT_OF_INDEXES;
static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;

typedef struct FdList {
    struct ub_fd fds[CB_MAX_FDS];
    uint32_t itemCount;
} FdList;

typedef void (*ObjectCallback)(struct flat_binder_object *obj, void *ctx);

static BOOL CALLBACK alloc_tls_slot(PINIT_ONCE first, PVOID paramPtr, PVOID *ctx)
{
    (void) first;
    (void) paramPtr;
    (void) ctx;
    tlsSlot = TlsAlloc();
    return tlsSlot != TLS_OUT_OF_INDEXES;
}

static int err(int kod)
{
    errno = kod;
    return -1;
}

int compat_is_binder_fd(int descriptor)
{
    return descriptor >= 0 && descriptor == binder_file;
}

void compat_binder_map(void *baseHandle, size_t span)
{
    field = baseHandle;
    map_size = (uint32_t) span;
}

int compat_binder_open(void)
{
    HANDLE empty;
    int descriptor;
    if (!WaitNamedPipeA(CB_PIPE_NAME, 5000) && GetLastError() == ERROR_FILE_NOT_FOUND)
        return err(ENOENT);
    empty = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    if (empty == INVALID_HANDLE_VALUE)
        return err(EACCES);
    descriptor = _open_osfhandle((intptr_t) empty, O_BINARY);
    if (descriptor < 0) {
        CloseHandle(empty);
        return -1;
    }
    binder_file = descriptor;
    return descriptor;
}

static int write_full(HANDLE pipeHandle, const void *payload, DWORD span)
{
    const char *p = (const char *) payload;
    while (span) {
        DWORD written = 0;
        if (!WriteFile(pipeHandle, p, span, &written, NULL) || !written)
            return 0;
        p += written;
        span -= written;
    }
    return 1;
}

static int read_full(HANDLE pipeHandle, void *payload, DWORD span)
{
    char *p = (char *) payload;
    while (span) {
        DWORD bytesRead = 0;
        if (!ReadFile(pipeHandle, p, span, &bytesRead, NULL) || !bytesRead)
            return 0;
        p += bytesRead;
        span -= bytesRead;
    }
    return 1;
}

static int sendCmd(HANDLE pipeHandle, const struct cb_request *req, const struct ub_fd *fds)
{
    struct cb_reply response;
    if (!write_full(pipeHandle, req, sizeof(*req)))
        return -ENODEV;
    if (req->fd_count && !write_full(pipeHandle, fds, req->fd_count * sizeof(*fds)))
        return -ENODEV;
    if (!read_full(pipeHandle, &response, sizeof(response)))
        return -ENODEV;
    return response.retVal;
}

static int simple_request(HANDLE pipeHandle, uint32_t kind, uint32_t val)
{
    struct cb_request req;
    memset(&req, 0, sizeof(req));
    req.kind = kind;
    req.val = val;
    return sendCmd(pipeHandle, &req, NULL);
}

static HANDLE open_connection(void)
{
    if (!InitOnceExecuteOnce(&init_once, alloc_tls_slot, NULL, NULL))
        return NULL;
    return (HANDLE) TlsGetValue(tlsSlot);
}

static HANDLE handle_client(void)
{
    struct cb_request req;
    HANDLE pipeHandle = open_connection();
    if (pipeHandle)
        return pipeHandle;
    for (;;) {
        pipeHandle = CreateFileA(CB_PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (pipeHandle != INVALID_HANDLE_VALUE)
            break;
        if (GetLastError() != ERROR_PIPE_BUSY)
            return NULL;
        WaitNamedPipeA(CB_PIPE_NAME, 1000);
    }
    memset(&req, 0, sizeof(req));
    req.kind = CB_HELLO;
    req.uid = getuid();
    req.map_base = (uint32_t) (uintptr_t) field;
    req.map_size = map_size;
    if (!write_full(pipeHandle, &req, sizeof(req)) || (max_threads && simple_request(pipeHandle, CB_MAX_THREADS, max_threads))) {
        CloseHandle(pipeHandle);
        return NULL;
    }
    TlsSetValue(tlsSlot, pipeHandle);
    return pipeHandle;
}

static void walk_fds(const struct binder_transaction_data *tr, ObjectCallback fn, void *ctx)
{
    const char *payload = (const char *) tr->data.ptr.buffer;
    const size_t *offsetList = (const size_t *) tr->data.ptr.offsets;
    size_t itemCount = tr->offsets_size / sizeof(size_t);
    size_t i;
    for (i = 0; i < itemCount; i++) {
        struct flat_binder_object *obj;
        if (offsetList[i] + sizeof(*obj) > tr->data_size)
            continue;
        obj = (struct flat_binder_object *) (payload + offsetList[i]);
        if (obj->type == BINDER_TYPE_FD)
            fn(obj, ctx);
    }
}

static void record_fd(struct flat_binder_object *obj, void *ctx)
{
    FdList *itemList = (FdList *) ctx;
    HANDLE file_ops = (HANDLE) _get_osfhandle((int) obj->handle);
    if (file_ops == INVALID_HANDLE_VALUE || itemList->itemCount >= CB_MAX_FDS)
        return;
    itemList->fds[itemList->itemCount].fd = (int32_t) obj->handle;
    itemList->fds[itemList->itemCount].winHandle = (uint32_t) (uintptr_t) file_ops;
    itemList->itemCount++;
}

static void fd_ac(struct flat_binder_object *obj, void *ctx)
{
    (void) ctx;
    obj->handle = _open_osfhandle((intptr_t) obj->handle, O_BINARY);
}

static void walk_stream(const char *head, const char *endPos, uint32_t first_cmd, uint32_t second, ObjectCallback fn,
                      void *ctx)
{
    while (head + sizeof(uint32_t) <= endPos) {
        uint32_t run_command;
        uint32_t span;
        memcpy(&run_command, head, sizeof(run_command));
        head += sizeof(run_command);
        span = _IOC_SIZE(run_command);
        if (span > (uint32_t) (endPos - head))
            break;
        if (run_command == first_cmd || run_command == second) {
            struct binder_transaction_data tr;
            memcpy(&tr, head, sizeof(tr));
            walk_fds(&tr, fn, ctx);
        }
        head += span;
    }
}

static int write_read(struct binder_write_read *bwr)
{
    struct cb_request req;
    FdList itemList;
    signed long prev = bwr->read_consumed;
    int retVal;
    HANDLE pipeHandle = handle_client();
    if (!pipeHandle)
        return err(ENODEV);
    itemList.itemCount = 0;
    if (bwr->write_size > bwr->write_consumed)
        walk_stream((const char *) bwr->write_buffer + bwr->write_consumed,
                  (const char *) bwr->write_buffer + bwr->write_size, BC_TRANSACTION, BC_REPLY, record_fd, &itemList);
    memset(&req, 0, sizeof(req));
    req.kind = CB_WRITE_READ;
    req.arg = (uint32_t) (uintptr_t) bwr;
    req.fd_count = itemList.itemCount;
    retVal = sendCmd(pipeHandle, &req, itemList.fds);
    if (retVal < 0)
        return err(-retVal);
    if (bwr->read_consumed > prev)
        walk_stream((const char *) bwr->read_buffer + prev, (const char *) bwr->read_buffer + bwr->read_consumed,
                  BR_TRANSACTION, BR_REPLY, fd_ac, NULL);
    return 0;
}

void compat_binder_close(void)
{
    HANDLE pipeHandle;
    binder_file = -1;
    pipeHandle = handle_client();
    if (pipeHandle)
        simple_request(pipeHandle, CB_FLUSH, 0);
}

int compat_close(int descriptor)
{
    if (compat_is_binder_fd(descriptor))
        compat_binder_close();
    compat_net_fd_close(descriptor);
    return _close(descriptor);
}

int compat_binder_ioctl(unsigned int request, void *arg)
{
    HANDLE pipeHandle;
    int retVal;
    switch (request) {
    case BINDER_VERSION:
        ((struct binder_version *) arg)->protocol_version = BINDER_CURRENT_PROTOCOL_VERSION;
        return 0;
    case BINDER_SET_MAX_THREADS:
        max_threads = (uint32_t) *(const size_t *) arg;
        pipeHandle = open_connection();
        if (pipeHandle) {
            retVal = simple_request(pipeHandle, CB_MAX_THREADS, max_threads);
            if (retVal < 0)
                return err(-retVal);
        }
        return 0;
    case BINDER_SET_CONTEXT_MGR:
        pipeHandle = handle_client();
        if (!pipeHandle)
            return err(ENODEV);
        retVal = simple_request(pipeHandle, CB_SET_CONTEXT_MGR, 0);
        return retVal < 0 ? err(-retVal) : 0;
    case BINDER_THREAD_EXIT:
        pipeHandle = open_connection();
        if (pipeHandle) {
            simple_request(pipeHandle, CB_THREAD_EXIT, 0);
            CloseHandle(pipeHandle);
            TlsSetValue(tlsSlot, NULL);
        }
        return 0;
    case BINDER_WRITE_READ:
        return write_read((struct binder_write_read *) arg);
    case BINDER_SET_IDLE_TIMEOUT:
    case BINDER_SET_IDLE_PRIORITY:
        return 0;
    default:
        return err(EINVAL);
    }
}
