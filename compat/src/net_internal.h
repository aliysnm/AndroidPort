#ifndef COMPAT_NET_INTERNAL_H
#define COMPAT_NET_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

typedef struct CompatAddr {
    int familyName;
    unsigned char raw[16];
} CompatAddr;

int compat_is_net_fd(int descriptor, uintptr_t *socket_ops);
int compat_net_fd_close(int descriptor);
int compat_net_fd_dup(int descriptor);
int compat_net_fd_is_nonblock(int descriptor);
void compat_net_fd_set_nonblock(int descriptor, int nonblock);

int compat_net_open(int familyName, int kind, int protocol, uintptr_t *socket_ops);
void compat_net_close(uintptr_t socket_ops);
int compat_net_dup(uintptr_t socket_ops, uintptr_t *newVal);
int compat_net_bind(uintptr_t socket_ops, const void *addr, int span);
int compat_net_connect(uintptr_t socket_ops, const void *addr, int span);
int compat_net_listen(uintptr_t socket_ops, int queue);
int compat_net_accept(uintptr_t socket_ops, uintptr_t *newVal, void *addr, int *span);
int compat_net_send(uintptr_t socket_ops, const void *payload, size_t dataLen, int flagSet, const void *addr, int addr_len);
int compat_net_recv(uintptr_t socket_ops, void *payload, size_t dataLen, int flagSet, void *addr, int *addr_len);
int compat_net_setsockopt(uintptr_t socket_ops, int level, int choice, const void *val, int span);
int compat_net_getsockopt(uintptr_t socket_ops, int level, int choice, void *val, int *span);
int compat_net_name(uintptr_t socket_ops, void *addr, int *span, int is_peer);
int compat_net_shutdown(uintptr_t socket_ops, int direction);
int compat_net_nonblock(uintptr_t socket_ops, int flagOn);
int compat_net_ready(uintptr_t socket_ops, int wanted);
int compat_net_pending(uintptr_t socket_ops, int *itemCount);
int compat_net_resolve(const char *itemName, int familyName, CompatAddr *arr, int maxVal);

#endif
