#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>
#include <linux/binder.h>
#include "compat.h"
#include "../../binder/protocol.h"

uid_t compat_getuid(void);

static int binder_file = -1;
static int map_memfd = -1;
static void *field = NULL;
static uint32_t map_size = 0;
static uint32_t max_threads = 0;
static pthread_key_t tls_key;
static pthread_once_t tls_once = PTHREAD_ONCE_INIT;

typedef struct {
    struct ub_fd meta[CB_MAX_FDS];
    int raw_fds[CB_MAX_FDS];
    uint32_t count;
} SendFdList;

typedef struct {
    int *fds;
    uint32_t count;
} RecvFdList;

static void close_tls_sock(void *ptr)
{
    int sock = (int) (intptr_t) ptr;
    if (sock > 0)
        close(sock - 1);
}

static void init_tls_key(void)
{
    pthread_key_create(&tls_key, close_tls_sock);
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

static int read_full(int sock, void *dest, size_t span)
{
    unsigned char *p = (unsigned char *) dest;
    while (span) {
        ssize_t n = recv(sock, p, span, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        p += (size_t) n;
        span -= (size_t) n;
    }
    return 1;
}

static int write_full(int sock, const void *src, size_t span)
{
    const unsigned char *p = (const unsigned char *) src;
    while (span) {
        ssize_t n = send(sock, p, span, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        p += (size_t) n;
        span -= (size_t) n;
    }
    return 1;
}

static int send_header_fds(int sock, const void *hdr, size_t hdr_len, const int *fds, uint32_t fd_count)
{
    struct msghdr msg;
    struct iovec iov;
    char cbuf[CMSG_SPACE(sizeof(int) * CB_MAX_FDS)];
    const unsigned char *p = (const unsigned char *) hdr;
    size_t sent = 0;
    while (sent < hdr_len) {
        ssize_t n;
        memset(&msg, 0, sizeof(msg));
        iov.iov_base = (void *) (p + sent);
        iov.iov_len = hdr_len - sent;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        if (sent == 0 && fd_count > 0) {
            struct cmsghdr *cm;
            msg.msg_control = cbuf;
            msg.msg_controllen = CMSG_SPACE(sizeof(int) * fd_count);
            cm = CMSG_FIRSTHDR(&msg);
            cm->cmsg_level = SOL_SOCKET;
            cm->cmsg_type = SCM_RIGHTS;
            cm->cmsg_len = CMSG_LEN(sizeof(int) * fd_count);
            memcpy(CMSG_DATA(cm), fds, sizeof(int) * fd_count);
        }
        n = sendmsg(sock, &msg, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        sent += (size_t) n;
    }
    return 1;
}

static int recv_header_fds(int sock, void *hdr, size_t hdr_len, int *fds, uint32_t max_fds, uint32_t *got_fds)
{
    struct msghdr msg;
    struct iovec iov;
    char cbuf[CMSG_SPACE(sizeof(int) * CB_MAX_FDS)];
    unsigned char *p = (unsigned char *) hdr;
    size_t got = 0;
    *got_fds = 0;
    while (got < hdr_len) {
        ssize_t n;
        memset(&msg, 0, sizeof(msg));
        iov.iov_base = p + got;
        iov.iov_len = hdr_len - got;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        if (got == 0) {
            msg.msg_control = cbuf;
            msg.msg_controllen = sizeof(cbuf);
        }
        n = recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        if (got == 0) {
            struct cmsghdr *cm;
            for (cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
                if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
                    uint32_t count = (uint32_t) ((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
                    uint32_t i;
                    int *src = (int *) CMSG_DATA(cm);
                    for (i = 0; i < count; i++) {
                        if (*got_fds < max_fds)
                            fds[(*got_fds)++] = src[i];
                        else
                            close(src[i]);
                    }
                }
            }
        }
        got += (size_t) n;
    }
    return 1;
}

static int open_connection(void)
{
    intptr_t v;
    pthread_once(&tls_once, init_tls_key);
    v = (intptr_t) pthread_getspecific(tls_key);
    return v > 0 ? (int) (v - 1) : -1;
}

static int simple_request(int sock, uint32_t kind, uint32_t val)
{
    struct cb_request req;
    struct cb_reply rep;
    uint32_t got = 0;
    memset(&req, 0, sizeof(req));
    req.kind = kind;
    req.val = val;
    if (!send_header_fds(sock, &req, sizeof(req), NULL, 0))
        return -ENODEV;
    if (!recv_header_fds(sock, &rep, sizeof(rep), NULL, 0, &got))
        return -ENODEV;
    return rep.retVal;
}

static int connect_binderd(void)
{
    struct sockaddr_un addr;
    char rt[256];
    char path[108];
    int sock;
    int attempt;
    compat_runtime_dir(rt, sizeof(rt));
    snprintf(path, sizeof(path), "%s/binder.sock", rt);
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    for (attempt = 0; attempt < 50; attempt++) {
        sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (sock < 0)
            return -1;
        if (connect(sock, (struct sockaddr *) &addr, sizeof(addr)) == 0)
            return sock;
        close(sock);
        usleep(50000);
    }
    return -1;
}

static int handle_client(void)
{
    struct cb_request req;
    int sock = open_connection();
    int send_fd = map_memfd;
    if (sock >= 0)
        return sock;
    sock = connect_binderd();
    if (sock < 0)
        return -1;
    memset(&req, 0, sizeof(req));
    req.kind = CB_HELLO;
    req.uid = (uint32_t) compat_getuid();
    req.map_base = (uint32_t) (uintptr_t) field;
    req.map_size = map_size;
    if (!send_header_fds(sock, &req, sizeof(req), send_fd >= 0 ? &send_fd : NULL, send_fd >= 0 ? 1 : 0)) {
        close(sock);
        return -1;
    }
    if (max_threads && simple_request(sock, CB_MAX_THREADS, max_threads) < 0) {
        close(sock);
        return -1;
    }
    pthread_setspecific(tls_key, (void *) (intptr_t) (sock + 1));
    return sock;
}

void *compat_binder_mmap(void *addr, size_t length, int prot, int flags)
{
    int fd = -1;
    void *mapped;
    int sock;
    (void) addr;
    (void) flags;
    if (!length)
        return MAP_FAILED;
#ifdef SYS_memfd_create
    fd = (int) syscall(SYS_memfd_create, "binder-map", MFD_CLOEXEC);
#endif
    if (fd < 0) {
        char path[256];
        snprintf(path, sizeof(path), "/tmp/androidport-binder-map-%d", (int) getpid());
        fd = open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd >= 0)
            unlink(path);
    }
    if (fd < 0)
        return MAP_FAILED;
    if (ftruncate(fd, (off_t) length) != 0) {
        close(fd);
        return MAP_FAILED;
    }
    mapped = mmap(NULL, length, prot | PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        return MAP_FAILED;
    }
    if (map_memfd >= 0)
        close(map_memfd);
    map_memfd = fd;
    field = mapped;
    map_size = (uint32_t) length;
    sock = open_connection();
    if (sock >= 0) {
        struct cb_request req;
        struct cb_reply rep;
        uint32_t got = 0;
        memset(&req, 0, sizeof(req));
        req.kind = CB_SET_MAP;
        req.map_base = (uint32_t) (uintptr_t) field;
        req.map_size = map_size;
        if (send_header_fds(sock, &req, sizeof(req), &fd, 1))
            recv_header_fds(sock, &rep, sizeof(rep), NULL, 0, &got);
    }
    return mapped;
}

int compat_binder_open(void)
{
    int fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    binder_file = fd;
    return fd;
}

static void record_send_fd(SendFdList *list, int fd)
{
    uint32_t i;
    if (fd < 0 || list->count >= CB_MAX_FDS)
        return;
    for (i = 0; i < list->count; i++) {
        if (list->meta[i].fd == fd)
            return;
    }
    list->meta[list->count].fd = fd;
    list->raw_fds[list->count] = fd;
    list->count++;
}

static void scan_tx_for_send(const struct binder_transaction_data *tr, SendFdList *fds, uint32_t *payload_len)
{
    const unsigned char *data = (const unsigned char *) tr->data.ptr.buffer;
    const size_t *offsets = (const size_t *) tr->data.ptr.offsets;
    size_t count = tr->offsets_size / sizeof(size_t);
    size_t i;
    *payload_len += (uint32_t) tr->data_size + (uint32_t) tr->offsets_size;
    for (i = 0; i < count; i++) {
        const struct flat_binder_object *obj;
        if (offsets[i] + sizeof(*obj) > tr->data_size)
            continue;
        obj = (const struct flat_binder_object *) (data + offsets[i]);
        if (obj->type == BINDER_TYPE_FD)
            record_send_fd(fds, (int) obj->handle);
    }
}

static void pack_tx_payload(const struct binder_transaction_data *tr, unsigned char *pbuf, uint32_t *pos)
{
    if (tr->data_size) {
        memcpy(pbuf + *pos, tr->data.ptr.buffer, tr->data_size);
        *pos += (uint32_t) tr->data_size;
    }
    if (tr->offsets_size) {
        memcpy(pbuf + *pos, tr->data.ptr.offsets, tr->offsets_size);
        *pos += (uint32_t) tr->offsets_size;
    }
}

static void patch_recv_fds(const unsigned char *head, const unsigned char *endPos, RecvFdList *rlist)
{
    while (head + sizeof(uint32_t) <= endPos) {
        uint32_t cmd;
        uint32_t span;
        memcpy(&cmd, head, sizeof(cmd));
        head += sizeof(cmd);
        span = _IOC_SIZE(cmd);
        if (span > (uint32_t) (endPos - head))
            break;
        if (cmd == BR_TRANSACTION || cmd == BR_REPLY) {
            struct binder_transaction_data tr;
            unsigned char *data;
            const size_t *offsets;
            size_t count;
            size_t i;
            memcpy(&tr, head, sizeof(tr));
            data = (unsigned char *) tr.data.ptr.buffer;
            offsets = (const size_t *) tr.data.ptr.offsets;
            count = tr.offsets_size / sizeof(size_t);
            for (i = 0; i < count; i++) {
                struct flat_binder_object *obj;
                uint32_t idx;
                if (offsets[i] + sizeof(*obj) > tr.data_size)
                    continue;
                obj = (struct flat_binder_object *) (data + offsets[i]);
                if (obj->type == BINDER_TYPE_FD) {
                    idx = (uint32_t) obj->handle;
                    obj->handle = (idx < rlist->count) ? (long) rlist->fds[idx] : -1;
                }
            }
        }
        head += span;
    }
}

static int write_read(struct binder_write_read *bwr)
{
    struct cb_request req;
    struct cb_reply rep;
    SendFdList send_fds;
    int recv_fds[CB_MAX_FDS];
    uint32_t got_fds = 0;
    uint32_t write_len = 0;
    uint32_t read_cap = 0;
    uint32_t payload_len = 0;
    unsigned char *pbuf = NULL;
    int sock = handle_client();
    if (sock < 0)
        return err(ENODEV);

    send_fds.count = 0;
    if (bwr->write_size > bwr->write_consumed) {
        const unsigned char *head = (const unsigned char *) bwr->write_buffer + bwr->write_consumed;
        const unsigned char *end = (const unsigned char *) bwr->write_buffer + bwr->write_size;
        const unsigned char *cur = head;
        write_len = (uint32_t) (end - head);
        while (cur + sizeof(uint32_t) <= end) {
            uint32_t cmd;
            uint32_t span;
            memcpy(&cmd, cur, sizeof(cmd));
            cur += sizeof(cmd);
            span = _IOC_SIZE(cmd);
            if (span > (uint32_t) (end - cur))
                break;
            if (cmd == BC_TRANSACTION || cmd == BC_REPLY) {
                struct binder_transaction_data tr;
                memcpy(&tr, cur, sizeof(tr));
                scan_tx_for_send(&tr, &send_fds, &payload_len);
            }
            cur += span;
        }
        if (payload_len) {
            uint32_t pos = 0;
            pbuf = (unsigned char *) malloc(payload_len);
            if (!pbuf)
                return err(ENOMEM);
            cur = head;
            while (cur + sizeof(uint32_t) <= end) {
                uint32_t cmd;
                uint32_t span;
                memcpy(&cmd, cur, sizeof(cmd));
                cur += sizeof(cmd);
                span = _IOC_SIZE(cmd);
                if (span > (uint32_t) (end - cur))
                    break;
                if (cmd == BC_TRANSACTION || cmd == BC_REPLY) {
                    struct binder_transaction_data tr;
                    memcpy(&tr, cur, sizeof(tr));
                    pack_tx_payload(&tr, pbuf, &pos);
                }
                cur += span;
            }
        }
    }

    if (bwr->read_size > bwr->read_consumed)
        read_cap = (uint32_t) (bwr->read_size - bwr->read_consumed);

    memset(&req, 0, sizeof(req));
    req.kind = CB_WRITE_READ;
    req.val = (uint32_t) bwr->read_consumed;
    req.write_len = write_len;
    req.read_cap = read_cap;
    req.payload_len = payload_len;
    req.fd_count = send_fds.count;

    if (!send_header_fds(sock, &req, sizeof(req), send_fds.raw_fds, send_fds.count) ||
        (send_fds.count && !write_full(sock, send_fds.meta, send_fds.count * sizeof(send_fds.meta[0]))) ||
        (write_len && !write_full(sock, (const unsigned char *) bwr->write_buffer + bwr->write_consumed, write_len)) ||
        (payload_len && !write_full(sock, pbuf, payload_len))) {
        free(pbuf);
        return err(ENODEV);
    }
    free(pbuf);

    if (!recv_header_fds(sock, &rep, sizeof(rep), recv_fds, CB_MAX_FDS, &got_fds))
        return err(ENODEV);

    bwr->write_consumed += (signed long) rep.write_consumed;
    if (rep.read_len > 0) {
        unsigned char *dst = (unsigned char *) bwr->read_buffer + bwr->read_consumed;
        if (rep.read_len > read_cap || !read_full(sock, dst, rep.read_len))
            return err(ENODEV);
        if (got_fds > 0) {
            RecvFdList rlist;
            rlist.fds = recv_fds;
            rlist.count = got_fds;
            patch_recv_fds(dst, dst + rep.read_len, &rlist);
        }
        bwr->read_consumed += (signed long) rep.read_len;
    }
    if (rep.retVal < 0)
        return err(-rep.retVal);
    return 0;
}

void compat_binder_close(void)
{
    int sock;
    binder_file = -1;
    sock = open_connection();
    if (sock >= 0)
        simple_request(sock, CB_FLUSH, 0);
}

int compat_binder_ioctl(unsigned int request, void *arg)
{
    int sock;
    int retVal;
    switch (request) {
    case BINDER_VERSION:
        ((struct binder_version *) arg)->protocol_version = BINDER_CURRENT_PROTOCOL_VERSION;
        return 0;
    case BINDER_SET_MAX_THREADS:
        max_threads = (uint32_t) *(const size_t *) arg;
        sock = open_connection();
        if (sock >= 0) {
            retVal = simple_request(sock, CB_MAX_THREADS, max_threads);
            if (retVal < 0)
                return err(-retVal);
        }
        return 0;
    case BINDER_SET_CONTEXT_MGR:
        sock = handle_client();
        if (sock < 0)
            return err(ENODEV);
        retVal = simple_request(sock, CB_SET_CONTEXT_MGR, 0);
        return retVal < 0 ? err(-retVal) : 0;
    case BINDER_THREAD_EXIT:
        sock = open_connection();
        if (sock >= 0) {
            simple_request(sock, CB_THREAD_EXIT, 0);
            close(sock);
            pthread_setspecific(tls_key, NULL);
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
