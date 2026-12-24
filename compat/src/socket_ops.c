#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "net_internal.h"
#include "../include/private_pipe.h"

#define AG_INET6 10

#define PIPE_BUF_SIZE (256 * 1024)
#define PIPE_PREFIX "\\\\.\\pipe\\compat-socket_ops-"

typedef struct SocketEndpoint {
    int fd;
    int kind;
    int net;
    int familyName;
    int nonblock;
    int duplex;
    uintptr_t socket_ops;
    HANDLE winHandle;
    char itemName[200];
    HANDLE pending;
    struct SocketEndpoint *nextItem;
} SocketEndpoint;

int compat_write(int fd, const void *buffer, unsigned int count);
void compat_wake(void);

static SocketEndpoint *endpoints;
static SRWLOCK lockObj = SRWLOCK_INIT;
static volatile LONG pair_counter;
static volatile LONG net_counter;

static int err(int kod)
{
    errno = kod;
    return -1;
}

static SocketEndpoint *find_endpoint(int fd)
{
    SocketEndpoint *u;
    for (u = endpoints; u; u = u->nextItem) {
        if (u->fd == fd)
            return u;
    }
    return NULL;
}

static int is_datagram(int kind)
{
    return kind == SOCK_SEQPACKET || kind == SOCK_DGRAM;
}

static HANDLE server_pipe(const char *itemName, int kind)
{
    DWORD opMode = is_datagram(kind) ? (PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE) : (PIPE_TYPE_BYTE | PIPE_READMODE_BYTE);
    return private_pipe(itemName, PIPE_ACCESS_DUPLEX, opMode | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                        PIPE_BUF_SIZE, PIPE_BUF_SIZE);
}

static HANDLE client_pipe(const char *itemName, int kind)
{
    HANDLE pipeHandle;
    for (;;) {
        pipeHandle = CreateFileA(itemName, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (pipeHandle != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY)
            break;
        if (!WaitNamedPipeA(itemName, 5000))
            break;
    }
    if (pipeHandle != INVALID_HANDLE_VALUE && is_datagram(kind)) {
        DWORD opMode = PIPE_READMODE_MESSAGE;
        SetNamedPipeHandleState(pipeHandle, &opMode, NULL, NULL);
    }
    return pipeHandle;
}

static int make_handle_fd(HANDLE winHandle)
{
    int fd = _open_osfhandle((intptr_t) winHandle, O_BINARY);
    if (fd < 0)
        CloseHandle(winHandle);
    return fd;
}

int socketpair(int domain, int type, int protocol, int descriptors[2])
{
    char itemName[128];
    HANDLE one, two;
    int kind = type & 0xf;
    (void) protocol;
    if (domain != AF_UNIX)
        return err(EAFNOSUPPORT);
    snprintf(itemName, sizeof(itemName), PIPE_PREFIX "pair-%lu-%ld-%lu", GetCurrentProcessId(),
             InterlockedIncrement(&pair_counter), GetTickCount());
    one = server_pipe(itemName, kind);
    if (one == INVALID_HANDLE_VALUE)
        return err(EMFILE);
    two = client_pipe(itemName, kind);
    if (two == INVALID_HANDLE_VALUE) {
        CloseHandle(one);
        return err(EMFILE);
    }
    ConnectNamedPipe(one, NULL);
    descriptors[0] = make_handle_fd(one);
    descriptors[1] = make_handle_fd(two);
    if (descriptors[0] < 0 || descriptors[1] < 0)
        return err(EMFILE);
    return 0;
}

static int make_endpoint(int kind)
{
    HANDLE empty;
    SocketEndpoint *u;
    int fd;
    empty = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    if (empty == INVALID_HANDLE_VALUE)
        return err(ENOMEM);
    fd = make_handle_fd(empty);
    if (fd < 0)
        return -1;
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(fd);
    if (!u) {
        u = (SocketEndpoint *) calloc(1, sizeof(*u));
        if (u) {
            u->fd = fd;
            u->nextItem = endpoints;
            endpoints = u;
        }
    }
    if (u) {
        u->kind = kind;
        u->net = 0;
        u->duplex = 0;
        u->familyName = AF_UNIX;
        u->nonblock = 0;
        u->socket_ops = 0;
        u->winHandle = (HANDLE) _get_osfhandle(fd);
        u->itemName[0] = 0;
        u->pending = NULL;
    }
    ReleaseSRWLockExclusive(&lockObj);
    if (!u) {
        _close(fd);
        return err(ENOMEM);
    }
    return fd;
}

static int make_net_fd(uintptr_t socket_ops, int familyName, int kind, int nonblock)
{
    int fd = make_endpoint(kind);
    SocketEndpoint *u;
    if (fd < 0) {
        compat_net_close(socket_ops);
        return -1;
    }
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(fd);
    u->net = 1;
    u->familyName = familyName;
    u->nonblock = nonblock;
    u->socket_ops = socket_ops;
    ReleaseSRWLockExclusive(&lockObj);
    InterlockedIncrement(&net_counter);
    return fd;
}

static int net_info(int fd, SocketEndpoint *copyBuf)
{
    SocketEndpoint *u;
    int retVal = 0;
    if (!net_counter || fd < 0)
        return 0;
    AcquireSRWLockShared(&lockObj);
    u = find_endpoint(fd);
    if (u && u->net && (HANDLE) _get_osfhandle(fd) == u->winHandle) {
        *copyBuf = *u;
        retVal = 1;
    }
    ReleaseSRWLockShared(&lockObj);
    return retVal;
}

int compat_is_net_fd(int fd, uintptr_t *socket_ops)
{
    SocketEndpoint u;
    if (!net_info(fd, &u))
        return 0;
    *socket_ops = u.socket_ops;
    return 1;
}

int compat_net_fd_close(int fd)
{
    SocketEndpoint *u;
    uintptr_t socket_ops = 0;
    int found = 0;
    if (!net_counter)
        return 0;
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(fd);
    if (u && u->net) {
        u->net = 0;
        socket_ops = u->socket_ops;
        found = 1;
    }
    ReleaseSRWLockExclusive(&lockObj);
    if (found)
        compat_net_close(socket_ops);
    return found;
}

int compat_net_fd_dup(int fd)
{
    SocketEndpoint u;
    uintptr_t newVal;
    int retVal;
    if (!net_info(fd, &u))
        return err(EBADF);
    retVal = compat_net_dup(u.socket_ops, &newVal);
    if (retVal < 0)
        return err(-retVal);
    return make_net_fd(newVal, u.familyName, u.kind, u.nonblock);
}

int compat_net_fd_is_nonblock(int fd)
{
    SocketEndpoint u;
    return net_info(fd, &u) ? u.nonblock : 0;
}

void compat_net_fd_set_nonblock(int fd, int nonblock)
{
    SocketEndpoint *u;
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(fd);
    if (u && u->net) {
        u->nonblock = nonblock;
        compat_net_nonblock(u->socket_ops, nonblock);
    }
    ReleaseSRWLockExclusive(&lockObj);
}

int socket(int domain, int type, int protocol)
{
    if (domain == AF_INET || domain == AG_INET6) {
        uintptr_t socket_ops;
        int retVal = compat_net_open(domain, type & 0xf, protocol, &socket_ops);
        if (retVal < 0)
            return err(-retVal);
        return make_net_fd(socket_ops, domain, type & 0xf, 0);
    }
    if (domain != AF_UNIX)
        return err(EAFNOSUPPORT);
    return make_endpoint(type & 0xf);
}

static int net_result(int retVal)
{
    return retVal < 0 ? err(-retVal) : retVal;
}

static void pipe_name(const struct sockaddr *address, socklen_t length, char *itemName, size_t span)
{
    const struct sockaddr_un *un = (const struct sockaddr_un *) address;
    int dataLen = (int) length - (int) offsetof(struct sockaddr_un, sun_path);
    const char *head = un->sun_path;
    char cleanName[160];
    int i, n = 0;
    if (dataLen > 0 && head[0] == 0) {
        head++;
        dataLen--;
    } else {
        dataLen = (int) strnlen(head, sizeof(un->sun_path));
        if (!strncmp(head, "/dev/socket/", 12)) {
            head += 12;
            dataLen -= 12;
        }
    }
    for (i = 0; i < dataLen && n < (int) sizeof(cleanName) - 1; i++)
        cleanName[n++] = (head[i] == '\\' || head[i] == 0) ? '_' : head[i];
    cleanName[n] = 0;
    snprintf(itemName, span, PIPE_PREFIX "%s", cleanName);
}

int bind(int descriptor, const struct sockaddr *address, socklen_t length)
{
    SocketEndpoint *u;
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_bind(net.socket_ops, address, length));
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(descriptor);
    if (u)
        pipe_name(address, length, u->itemName, sizeof(u->itemName));
    ReleaseSRWLockExclusive(&lockObj);
    return u ? 0 : err(ENOTSOCK);
}

int listen(int descriptor, int backlog)
{
    SocketEndpoint *u;
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_listen(net.socket_ops, backlog));
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(descriptor);
    if (u && u->itemName[0] && !u->pending) {
        u->pending = server_pipe(u->itemName, u->kind);
        if (u->pending == INVALID_HANDLE_VALUE)
            u->pending = NULL;
    }
    ReleaseSRWLockExclusive(&lockObj);
    return u && u->pending ? 0 : err(EADDRINUSE);
}

int accept(int descriptor, struct sockaddr *address, socklen_t *length)
{
    SocketEndpoint *u;
    HANDLE pipeHandle;
    int kind;
    char itemName[200];
    SocketEndpoint net;
    if (net_info(descriptor, &net)) {
        uintptr_t newVal;
        int retVal = compat_net_accept(net.socket_ops, &newVal, address, length);
        if (retVal < 0)
            return err(-retVal);
        return make_net_fd(newVal, net.familyName, net.kind, 0);
    }
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(descriptor);
    if (!u || !u->pending) {
        ReleaseSRWLockExclusive(&lockObj);
        return err(EINVAL);
    }
    pipeHandle = u->pending;
    kind = u->kind;
    strcpy(itemName, u->itemName);
    ReleaseSRWLockExclusive(&lockObj);
    if (!ConnectNamedPipe(pipeHandle, NULL) && GetLastError() != ERROR_PIPE_CONNECTED)
        return err(ECONNABORTED);
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(descriptor);
    if (u)
        u->pending = server_pipe(itemName, kind);
    ReleaseSRWLockExclusive(&lockObj);
    if (address && length && *length >= (socklen_t) sizeof(sa_family_t)) {
        address->sa_family = AF_UNIX;
        *length = sizeof(sa_family_t);
    }
    return make_handle_fd(pipeHandle);
}

int connect(int descriptor, const struct sockaddr *address, socklen_t length)
{
    SocketEndpoint *u;
    HANDLE pipeHandle;
    char itemName[200];
    int kind, newVal;
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_connect(net.socket_ops, address, length));
    AcquireSRWLockExclusive(&lockObj);
    u = find_endpoint(descriptor);
    kind = u ? u->kind : SOCK_STREAM;
    ReleaseSRWLockExclusive(&lockObj);
    if (!u)
        return err(ENOTSOCK);
    pipe_name(address, length, itemName, sizeof(itemName));
    pipeHandle = client_pipe(itemName, kind);
    if (pipeHandle == INVALID_HANDLE_VALUE)
        return err(ECONNREFUSED);
    newVal = make_handle_fd(pipeHandle);
    if (newVal < 0)
        return err(EMFILE);
    if (_dup2(newVal, descriptor) != 0) {
        _close(newVal);
        return err(EBADF);
    }
    _close(newVal);
    if (!is_datagram(kind)) {
        AcquireSRWLockExclusive(&lockObj);
        u = find_endpoint(descriptor);
        if (u) {
            u->winHandle = (HANDLE) _get_osfhandle(descriptor);
            u->duplex = 1;
        }
        ReleaseSRWLockExclusive(&lockObj);
    }
    return 0;
}

int shutdown(int descriptor, int how)
{
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_shutdown(net.socket_ops, how));
    return 0;
}

int setsockopt(int descriptor, int level, int option, const void *value, socklen_t length)
{
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_setsockopt(net.socket_ops, level, option, value, length));
    return 0;
}

int getsockopt(int descriptor, int level, int option, void *value, socklen_t *length)
{
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_getsockopt(net.socket_ops, level, option, value, length));
    if (!value || !length)
        return err(EFAULT);
    memset(value, 0, *length);
    if (level == SOL_SOCKET && option == SO_PEERCRED && *length >= (socklen_t) sizeof(struct ucred)) {
        ((struct ucred *) value)->pid = (int) GetCurrentProcessId();
        *length = sizeof(struct ucred);
    }
    return 0;
}

static int sendCmd(HANDLE pipeHandle, const void *buffer, size_t length)
{
    DWORD written = 0;
    if (!WriteFile(pipeHandle, buffer, (DWORD) length, &written, NULL)) {
        DWORD kod = GetLastError();
        return err(kod == ERROR_NO_DATA || kod == ERROR_BROKEN_PIPE || kod == ERROR_PIPE_NOT_CONNECTED ? EPIPE : EIO);
    }
    if (!written && length)
        return err(EAGAIN);
    return (int) written;
}

static int is_duplex(int descriptor, HANDLE pipeHandle)
{
    SocketEndpoint *u;
    int retVal;
    AcquireSRWLockShared(&lockObj);
    u = find_endpoint(descriptor);
    retVal = u && u->duplex && u->winHandle == pipeHandle;
    ReleaseSRWLockShared(&lockObj);
    return retVal;
}

static void await_data(HANDLE pipeHandle)
{
    DWORD pending = 0, pause = 1, mode = 0;
    if (GetNamedPipeHandleStateA(pipeHandle, &mode, NULL, NULL, NULL, NULL, 0) && (mode & PIPE_NOWAIT))
        return;
    while (PeekNamedPipe(pipeHandle, NULL, 0, NULL, &pending, NULL) && !pending) {
        Sleep(pause);
        if (pause < 16)
            pause *= 2;
    }
}

static int getInstance(HANDLE pipeHandle, void *buffer, size_t length, int flags)
{
    DWORD bytesRead = 0, pending = 0;
    if (flags & (MSG_DONTWAIT | MSG_PEEK)) {
        if (!PeekNamedPipe(pipeHandle, NULL, 0, NULL, &pending, NULL))
            return GetLastError() == ERROR_BROKEN_PIPE ? 0 : err(EIO);
        if (!pending && (flags & MSG_DONTWAIT))
            return err(EAGAIN);
    }
    if (flags & MSG_PEEK) {
        if (!PeekNamedPipe(pipeHandle, buffer, (DWORD) length, &bytesRead, NULL, NULL))
            return err(EIO);
        return (int) bytesRead;
    }
    if (!ReadFile(pipeHandle, buffer, (DWORD) length, &bytesRead, NULL)) {
        DWORD kod = GetLastError();
        if (kod == ERROR_MORE_DATA)
            return (int) bytesRead;
        if (kod == ERROR_BROKEN_PIPE || kod == ERROR_PIPE_NOT_CONNECTED)
            return 0;
        return err(kod == ERROR_NO_DATA ? EAGAIN : EIO);
    }
    return (int) bytesRead;
}

int send(int descriptor, const void *buffer, size_t length, int flags)
{
    HANDLE pipeHandle = (HANDLE) _get_osfhandle(descriptor);
    int retVal;
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_send(net.socket_ops, buffer, length, flags, NULL, 0));
    if (pipeHandle == INVALID_HANDLE_VALUE)
        return err(EBADF);
    if (GetFileType(pipeHandle) != FILE_TYPE_PIPE)
        return compat_write(descriptor, buffer, (unsigned int) length);
    retVal = sendCmd(pipeHandle, buffer, length);
    if (retVal > 0)
        compat_wake();
    return retVal;
}

int recv(int descriptor, void *buffer, size_t length, int flags)
{
    HANDLE pipeHandle = (HANDLE) _get_osfhandle(descriptor);
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_recv(net.socket_ops, buffer, length, flags, NULL, NULL));
    if (pipeHandle == INVALID_HANDLE_VALUE)
        return err(EBADF);
    if (!(flags & MSG_DONTWAIT) && is_duplex(descriptor, pipeHandle))
        await_data(pipeHandle);
    return getInstance(pipeHandle, buffer, length, flags);
}

int sendto(int descriptor, const void *buffer, size_t length, int flags, const struct sockaddr *address, socklen_t address_length)
{
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_send(net.socket_ops, buffer, length, flags, address, address_length));
    return send(descriptor, buffer, length, flags);
}

int recvfrom(int descriptor, void *buffer, size_t length, int flags, struct sockaddr *address, socklen_t *address_length)
{
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_recv(net.socket_ops, buffer, length, flags, address, address_length));
    if (address_length)
        *address_length = 0;
    return recv(descriptor, buffer, length, flags);
}

static int get_sock_name(int descriptor, struct sockaddr *address, socklen_t *length, int is_peer)
{
    SocketEndpoint net;
    if (!address || !length)
        return err(EFAULT);
    if (net_info(descriptor, &net)) {
        int retVal = compat_net_name(net.socket_ops, address, length, is_peer);
        if (retVal == -EINVAL && !is_peer) {
            int span = net.familyName == AG_INET6 ? 28 : 16;
            memset(address, 0, *length < span ? *length : span);
            address->sa_family = (sa_family_t) net.familyName;
            *length = span;
            return 0;
        }
        return net_result(retVal);
    }
    if (*length >= (socklen_t) sizeof(sa_family_t)) {
        address->sa_family = AF_UNIX;
        *length = sizeof(sa_family_t);
    }
    return 0;
}

int getsockname(int descriptor, struct sockaddr *address, socklen_t *length)
{
    return get_sock_name(descriptor, address, length, 0);
}

int getpeername(int descriptor, struct sockaddr *address, socklen_t *length)
{
    return get_sock_name(descriptor, address, length, 1);
}

int sendmsg(int descriptor, const struct msghdr *message, int flags)
{
    size_t total = 0, i;
    char *buf, *loc;
    int retVal;
    SocketEndpoint net;
    int inet = net_info(descriptor, &net);
    if (!inet && message->msg_iovlen == 1)
        return compat_write(descriptor, message->msg_iov[0].iov_base, (unsigned int) message->msg_iov[0].iov_len);
    for (i = 0; i < message->msg_iovlen; i++)
        total += message->msg_iov[i].iov_len;
    buf = (char *) malloc(total ? total : 1);
    if (!buf)
        return err(ENOMEM);
    for (loc = buf, i = 0; i < message->msg_iovlen; i++) {
        memcpy(loc, message->msg_iov[i].iov_base, message->msg_iov[i].iov_len);
        loc += message->msg_iov[i].iov_len;
    }
    if (inet)
        retVal = net_result(compat_net_send(net.socket_ops, buf, total, flags, message->msg_name, message->msg_namelen));
    else
        retVal = compat_write(descriptor, buf, (unsigned int) total);
    free(buf);
    return retVal;
}

int recvmsg(int descriptor, struct msghdr *message, int flags)
{
    SocketEndpoint net;
    if (message->msg_iovlen && net_info(descriptor, &net)) {
        message->msg_controllen = 0;
        message->msg_flags = 0;
        return net_result(compat_net_recv(net.socket_ops, (void *) message->msg_iov[0].iov_base, message->msg_iov[0].iov_len, flags,
                                   message->msg_name, &message->msg_namelen));
    }
    message->msg_controllen = 0;
    message->msg_flags = 0;
    if (!message->msg_iovlen)
        return 0;
    return recv(descriptor, (void *) message->msg_iov[0].iov_base, message->msg_iov[0].iov_len, flags);
}

int compat_read(int descriptor, void *buffer, unsigned int count)
{
    HANDLE file_ops = (HANDLE) _get_osfhandle(descriptor);
    SocketEndpoint net;
    if (net_info(descriptor, &net))
        return net_result(compat_net_recv(net.socket_ops, buffer, count, 0, NULL, NULL));
    if (file_ops != INVALID_HANDLE_VALUE && GetFileType(file_ops) == FILE_TYPE_PIPE) {
        DWORD opMode = 0, pending = 0;
        if (GetNamedPipeHandleStateA(file_ops, &opMode, NULL, NULL, NULL, NULL, 0) && (opMode & PIPE_NOWAIT)) {
            if (PeekNamedPipe(file_ops, NULL, 0, NULL, &pending, NULL) && !pending)
                return err(EAGAIN);
        }
    }
    return _read(descriptor, buffer, count);
}
