#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <errno.h>
#include <string.h>
#include "net_internal.h"

#define L_INET 2
#define L_INET6 10
#define L_POLLIN 0x1
#define L_POLLOUT 0x4
#define L_POLLERR 0x8
#define L_POLLHUP 0x10
#define L_MSG_OOB 0x1
#define L_MSG_PEEK 0x2
#define L_MSG_DONTWAIT 0x40
#define L_MSG_WAITALL 0x100
#define L_SOL_SOCKET 1
#define L_SOL_IP 0
#define L_SOL_TCP 6
#define L_SOL_IPV6 41

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

static INIT_ONCE setup = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK start(PINIT_ONCE one, PVOID arg, PVOID *ctx)
{
    WSADATA payload;
    (void) one;
    (void) arg;
    (void) ctx;
    return WSAStartup(MAKEWORD(2, 2), &payload) == 0;
}

static void ctor(void)
{
    InitOnceExecuteOnce(&setup, start, NULL, NULL);
}

static int err_code(int kod)
{
    switch (kod) {
    case WSAEWOULDBLOCK: return EAGAIN;
    case WSAEINPROGRESS: return EINPROGRESS;
    case WSAEALREADY: return EALREADY;
    case WSAENOTSOCK: return EBADF;
    case WSAEINTR: return EBADF;
    case WSAEDESTADDRREQ: return EDESTADDRREQ;
    case WSAEMSGSIZE: return EMSGSIZE;
    case WSAEPROTOTYPE: return EPROTOTYPE;
    case WSAENOPROTOOPT: return ENOPROTOOPT;
    case WSAEPROTONOSUPPORT: return EPROTONOSUPPORT;
    case WSAEOPNOTSUPP: return EOPNOTSUPP;
    case WSAEAFNOSUPPORT: return EAFNOSUPPORT;
    case WSAEADDRINUSE: return EADDRINUSE;
    case WSAEADDRNOTAVAIL: return EADDRNOTAVAIL;
    case WSAENETDOWN: return ENETDOWN;
    case WSAENETUNREACH: return ENETUNREACH;
    case WSAENETRESET: return ENETRESET;
    case WSAECONNABORTED: return ECONNABORTED;
    case WSAECONNRESET: return ECONNRESET;
    case WSAENOBUFS: return ENOBUFS;
    case WSAEISCONN: return EISCONN;
    case WSAENOTCONN: return ENOTCONN;
    case WSAESHUTDOWN: return EPIPE;
    case WSAETIMEDOUT: return ETIMEDOUT;
    case WSAECONNREFUSED: return ECONNREFUSED;
    case WSAEHOSTUNREACH: return EHOSTUNREACH;
    case WSAEINVAL: return EINVAL;
    case WSAEFAULT: return EFAULT;
    case WSAEACCES: return EACCES;
    case WSAEMFILE: return EMFILE;
    default: return EIO;
    }
}

static int last_err(void)
{
    return -err_code(WSAGetLastError());
}

static int convert_addr(const void *srcRef, int span, struct sockaddr_storage *dest, int *dest_len)
{
    unsigned short familyName;
    if (!srcRef || span < 2)
        return -EINVAL;
    memcpy(&familyName, srcRef, sizeof(familyName));
    memset(dest, 0, sizeof(*dest));
    if (familyName == L_INET && span >= (int) sizeof(struct sockaddr_in)) {
        memcpy(dest, srcRef, sizeof(struct sockaddr_in));
        dest->ss_family = AF_INET;
        *dest_len = sizeof(struct sockaddr_in);
        return 0;
    }
    if (familyName == L_INET6 && span >= (int) sizeof(struct sockaddr_in6)) {
        memcpy(dest, srcRef, sizeof(struct sockaddr_in6));
        dest->ss_family = AF_INET6;
        *dest_len = sizeof(struct sockaddr_in6);
        return 0;
    }
    return -EAFNOSUPPORT;
}

static void restore_addr(const struct sockaddr_storage *srcRef, void *dest, int *span)
{
    struct sockaddr_storage copyBuf = *srcRef;
    int dataLen = 0;
    if (!dest || !span)
        return;
    if (srcRef->ss_family == AF_INET) {
        copyBuf.ss_family = L_INET;
        dataLen = sizeof(struct sockaddr_in);
    } else if (srcRef->ss_family == AF_INET6) {
        copyBuf.ss_family = L_INET6;
        dataLen = sizeof(struct sockaddr_in6);
    }
    if (dataLen)
        memcpy(dest, &copyBuf, *span < dataLen ? *span : dataLen);
    *span = dataLen;
}

static void init_socket(SOCKET s, int familyName, int kind)
{
    DWORD closed = 0, returned = 0;
    BOOL falseVal = FALSE;
    SetHandleInformation((HANDLE) s, HANDLE_FLAG_INHERIT, 0);
    if (familyName == L_INET6)
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *) &closed, sizeof(closed));
    if (kind == 2)
        WSAIoctl(s, SIO_UDP_CONNRESET, &falseVal, sizeof(falseVal), NULL, 0, &returned, NULL, NULL);
}

int compat_net_open(int familyName, int kind, int protocol, uintptr_t *socket_ops)
{
    SOCKET s;
    ctor();
    s = socket(familyName == L_INET6 ? AF_INET6 : AF_INET, kind == 2 ? SOCK_DGRAM : kind == 3 ? SOCK_RAW : SOCK_STREAM, protocol);
    if (s == INVALID_SOCKET)
        return last_err();
    init_socket(s, familyName, kind);
    *socket_ops = (uintptr_t) s;
    return 0;
}

void compat_net_close(uintptr_t socket_ops)
{
    closesocket((SOCKET) socket_ops);
}

int compat_net_dup(uintptr_t socket_ops, uintptr_t *newVal)
{
    HANDLE copyBuf = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), (HANDLE) socket_ops, GetCurrentProcess(), &copyBuf, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return -EMFILE;
    *newVal = (uintptr_t) copyBuf;
    return 0;
}

int compat_net_bind(uintptr_t socket_ops, const void *addr, int span)
{
    struct sockaddr_storage dest;
    int dest_len = 0;
    int retVal = convert_addr(addr, span, &dest, &dest_len);
    if (retVal < 0)
        return retVal;
    return bind((SOCKET) socket_ops, (struct sockaddr *) &dest, dest_len) ? last_err() : 0;
}

int compat_net_connect(uintptr_t socket_ops, const void *addr, int span)
{
    struct sockaddr_storage dest;
    int dest_len = 0, kod;
    int retVal = convert_addr(addr, span, &dest, &dest_len);
    if (retVal < 0)
        return retVal;
    if (!connect((SOCKET) socket_ops, (struct sockaddr *) &dest, dest_len))
        return 0;
    kod = WSAGetLastError();
    return kod == WSAEWOULDBLOCK ? -EINPROGRESS : -err_code(kod);
}

int compat_net_listen(uintptr_t socket_ops, int queue)
{
    return listen((SOCKET) socket_ops, queue) ? last_err() : 0;
}

int compat_net_accept(uintptr_t socket_ops, uintptr_t *newVal, void *addr, int *span)
{
    struct sockaddr_storage is_peer;
    int peer_len = sizeof(is_peer);
    SOCKET s;
    memset(&is_peer, 0, sizeof(is_peer));
    s = accept((SOCKET) socket_ops, (struct sockaddr *) &is_peer, &peer_len);
    if (s == INVALID_SOCKET)
        return last_err();
    SetHandleInformation((HANDLE) s, HANDLE_FLAG_INHERIT, 0);
    restore_addr(&is_peer, addr, span);
    *newVal = (uintptr_t) s;
    return 0;
}

int compat_net_ready(uintptr_t socket_ops, int wanted)
{
    WSAPOLLFD req;
    int retVal = 0;
    req.fd = (SOCKET) socket_ops;
    req.events = 0;
    req.revents = 0;
    if (wanted & L_POLLIN)
        req.events |= POLLRDNORM;
    if (wanted & L_POLLOUT)
        req.events |= POLLWRNORM;
    if (WSAPoll(&req, 1, 0) <= 0)
        return 0;
    if (req.revents & POLLRDNORM)
        retVal |= L_POLLIN;
    if (req.revents & POLLWRNORM)
        retVal |= L_POLLOUT;
    if (req.revents & (POLLERR | POLLNVAL))
        retVal |= L_POLLERR;
    if (req.revents & POLLHUP)
        retVal |= L_POLLHUP;
    return retVal;
}

int compat_net_send(uintptr_t socket_ops, const void *payload, size_t dataLen, int flagSet, const void *addr, int addr_len)
{
    struct sockaddr_storage dest;
    int dest_len = 0, n, retVal, winFlags = (flagSet & L_MSG_OOB) ? MSG_OOB : 0;
    if (addr && addr_len) {
        retVal = convert_addr(addr, addr_len, &dest, &dest_len);
        if (retVal < 0)
            return retVal;
    }
    if ((flagSet & L_MSG_DONTWAIT) && !(compat_net_ready(socket_ops, L_POLLOUT) & (L_POLLOUT | L_POLLERR | L_POLLHUP)))
        return -EAGAIN;
    if (dest_len)
        n = sendto((SOCKET) socket_ops, (const char *) payload, (int) dataLen, winFlags, (struct sockaddr *) &dest, dest_len);
    else
        n = send((SOCKET) socket_ops, (const char *) payload, (int) dataLen, winFlags);
    if (n != SOCKET_ERROR)
        return n;
    n = WSAGetLastError();
    return n == WSAETIMEDOUT ? -EAGAIN : -err_code(n);
}

int compat_net_recv(uintptr_t socket_ops, void *payload, size_t dataLen, int flagSet, void *addr, int *addr_len)
{
    struct sockaddr_storage from_thread;
    int from_len = sizeof(from_thread), n, winFlags = 0, kod;
    if ((flagSet & L_MSG_DONTWAIT) && !compat_net_ready(socket_ops, L_POLLIN))
        return -EAGAIN;
    if (flagSet & L_MSG_PEEK)
        winFlags |= MSG_PEEK;
    if (flagSet & L_MSG_OOB)
        winFlags |= MSG_OOB;
    if (flagSet & L_MSG_WAITALL)
        winFlags |= MSG_WAITALL;
    memset(&from_thread, 0, sizeof(from_thread));
    n = recvfrom((SOCKET) socket_ops, (char *) payload, (int) dataLen, winFlags, (struct sockaddr *) &from_thread, &from_len);
    if (n == SOCKET_ERROR) {
        kod = WSAGetLastError();
        if (kod == WSAEMSGSIZE)
            n = (int) dataLen;
        else if (kod == WSAESHUTDOWN)
            return 0;
        else if (kod == WSAETIMEDOUT)
            return -EAGAIN;
        else
            return -err_code(kod);
    }
    restore_addr(&from_thread, addr, addr_len);
    return n;
}

static int map_sockopt(int level, int choice, int *win_level, int *win_opt)
{
    static const int opt_map[][4] = {
        { L_SOL_SOCKET, 6, SOL_SOCKET, SO_BROADCAST },
        { L_SOL_SOCKET, 7, SOL_SOCKET, SO_SNDBUF },
        { L_SOL_SOCKET, 8, SOL_SOCKET, SO_RCVBUF },
        { L_SOL_SOCKET, 9, SOL_SOCKET, SO_KEEPALIVE },
        { L_SOL_SOCKET, 10, SOL_SOCKET, SO_OOBINLINE },
        { L_SOL_SOCKET, 3, SOL_SOCKET, SO_TYPE },
        { L_SOL_TCP, 1, IPPROTO_TCP, TCP_NODELAY },
        { L_SOL_IP, 2, IPPROTO_IP, IP_TTL },
        { L_SOL_IP, 33, IPPROTO_IP, IP_MULTICAST_TTL },
        { L_SOL_IP, 34, IPPROTO_IP, IP_MULTICAST_LOOP },
        { L_SOL_IPV6, 16, IPPROTO_IPV6, IPV6_UNICAST_HOPS },
        { L_SOL_IPV6, 18, IPPROTO_IPV6, IPV6_MULTICAST_HOPS },
        { L_SOL_IPV6, 19, IPPROTO_IPV6, IPV6_MULTICAST_LOOP },
        { L_SOL_IPV6, 26, IPPROTO_IPV6, IPV6_V6ONLY }
    };
    size_t i;
    for (i = 0; i < sizeof(opt_map) / sizeof(opt_map[0]); i++) {
        if (opt_map[i][0] == level && opt_map[i][1] == choice) {
            *win_level = opt_map[i][2];
            *win_opt = opt_map[i][3];
            return 1;
        }
    }
    return 0;
}

int compat_net_setsockopt(uintptr_t socket_ops, int level, int choice, const void *val, int span)
{
    int win_level, win_opt;
    const int *itemCount = (const int *) val;
    if (!val)
        return -EFAULT;
    if (level == L_SOL_SOCKET && (choice == 20 || choice == 21) && span >= 8) {
        DWORD ms = (DWORD) (itemCount[0] * 1000 + (itemCount[1] + 999) / 1000);
        return setsockopt((SOCKET) socket_ops, SOL_SOCKET, choice == 20 ? SO_RCVTIMEO : SO_SNDTIMEO, (const char *) &ms, sizeof(ms)) ? last_err() : 0;
    }
    if (level == L_SOL_SOCKET && choice == 13 && span >= 8) {
        struct linger wait_for_log;
        wait_for_log.l_onoff = (u_short) itemCount[0];
        wait_for_log.l_linger = (u_short) itemCount[1];
        return setsockopt((SOCKET) socket_ops, SOL_SOCKET, SO_LINGER, (const char *) &wait_for_log, sizeof(wait_for_log)) ? last_err() : 0;
    }
    if (map_sockopt(level, choice, &win_level, &win_opt))
        setsockopt((SOCKET) socket_ops, win_level, win_opt, (const char *) val, span);
    return 0;
}

int compat_net_getsockopt(uintptr_t socket_ops, int level, int choice, void *val, int *span)
{
    int win_level, win_opt, itemCount = 0, dataLen = sizeof(itemCount);
    if (!val || !span)
        return -EFAULT;
    memset(val, 0, *span);
    if (level == L_SOL_SOCKET && choice == 4) {
        if (getsockopt((SOCKET) socket_ops, SOL_SOCKET, SO_ERROR, (char *) &itemCount, &dataLen))
            return last_err();
        itemCount = itemCount ? err_code(itemCount) : 0;
    } else if (level == L_SOL_SOCKET && (choice == 20 || choice == 21)) {
        DWORD ms = 0;
        int ms_len = sizeof(ms);
        int sure[2];
        getsockopt((SOCKET) socket_ops, SOL_SOCKET, choice == 20 ? SO_RCVTIMEO : SO_SNDTIMEO, (char *) &ms, &ms_len);
        sure[0] = (int) (ms / 1000);
        sure[1] = (int) (ms % 1000) * 1000;
        *span = *span < 8 ? *span : 8;
        memcpy(val, sure, *span);
        return 0;
    } else if (level == L_SOL_SOCKET && choice == 13) {
        struct linger wait_for_log;
        int wait_len = sizeof(wait_for_log);
        int pair[2] = { 0, 0 };
        if (!getsockopt((SOCKET) socket_ops, SOL_SOCKET, SO_LINGER, (char *) &wait_for_log, &wait_len)) {
            pair[0] = wait_for_log.l_onoff;
            pair[1] = wait_for_log.l_linger;
        }
        *span = *span < 8 ? *span : 8;
        memcpy(val, pair, *span);
        return 0;
    } else if (map_sockopt(level, choice, &win_level, &win_opt)) {
        if (getsockopt((SOCKET) socket_ops, win_level, win_opt, (char *) &itemCount, &dataLen))
            return last_err();
    }
    *span = *span < (int) sizeof(itemCount) ? *span : (int) sizeof(itemCount);
    memcpy(val, &itemCount, *span);
    return 0;
}

int compat_net_name(uintptr_t socket_ops, void *addr, int *span, int is_peer)
{
    struct sockaddr_storage loc;
    int local_len = sizeof(loc);
    int retVal;
    memset(&loc, 0, sizeof(loc));
    retVal = is_peer ? getpeername((SOCKET) socket_ops, (struct sockaddr *) &loc, &local_len)
                  : getsockname((SOCKET) socket_ops, (struct sockaddr *) &loc, &local_len);
    if (retVal)
        return last_err();
    restore_addr(&loc, addr, span);
    return 0;
}

int compat_net_shutdown(uintptr_t socket_ops, int direction)
{
    return shutdown((SOCKET) socket_ops, direction) ? last_err() : 0;
}

int compat_net_nonblock(uintptr_t socket_ops, int flagOn)
{
    u_long opMode = flagOn ? 1 : 0;
    return ioctlsocket((SOCKET) socket_ops, FIONBIO, &opMode) ? last_err() : 0;
}

int compat_net_pending(uintptr_t socket_ops, int *itemCount)
{
    u_long avail = 0;
    if (ioctlsocket((SOCKET) socket_ops, FIONREAD, &avail))
        return last_err();
    *itemCount = (int) avail;
    return 0;
}

int compat_net_resolve(const char *itemName, int familyName, CompatAddr *arr, int maxVal)
{
    struct addrinfo hint, *retVal = NULL, *p;
    int itemCount = 0, kind;
    ctor();
    memset(&hint, 0, sizeof(hint));
    hint.ai_family = familyName == L_INET ? AF_INET : familyName == L_INET6 ? AF_INET6 : AF_UNSPEC;
    hint.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(itemName, NULL, &hint, &retVal))
        return -1;
    for (kind = 0; kind < 2; kind++) {
        for (p = retVal; p && itemCount < maxVal; p = p->ai_next) {
            if (p->ai_family != (kind ? AF_INET6 : AF_INET))
                continue;
            memset(&arr[itemCount], 0, sizeof(arr[itemCount]));
            if (kind) {
                arr[itemCount].familyName = L_INET6;
                memcpy(arr[itemCount].raw, &((struct sockaddr_in6 *) p->ai_addr)->sin6_addr, 16);
            } else {
                arr[itemCount].familyName = L_INET;
                memcpy(arr[itemCount].raw, &((struct sockaddr_in *) p->ai_addr)->sin_addr, 4);
            }
            itemCount++;
        }
    }
    freeaddrinfo(retVal);
    return itemCount;
}
