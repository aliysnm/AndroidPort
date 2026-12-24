#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <io.h>
#include <stdarg.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/file.h>
#include "net_internal.h"

#define LOCK_OFFSET 0x7fffffffUL

static void __attribute__((constructor)) set_binary_mode(void)
{
    int descriptor;
    _fmode = _O_BINARY;
    do {
        descriptor = _open("NUL", _O_RDWR | _O_BINARY);
    } while (descriptor >= 0 && descriptor < 3);
    if (descriptor >= 0)
        _close(descriptor);
}

static HANDLE winHandle(int descriptor)
{
    HANDLE retVal = (HANDLE) _get_osfhandle(descriptor);
    if (retVal == INVALID_HANDLE_VALUE)
        errno = EBADF;
    return retVal;
}

int fcntl(int descriptor, int command, ...)
{
    HANDLE file_ops = winHandle(descriptor);
    uintptr_t socket_ops;
    if (file_ops == INVALID_HANDLE_VALUE)
        return -1;
    if (compat_is_net_fd(descriptor, &socket_ops)) {
        va_list itemList;
        int val;
        if (command == F_DUPFD)
            return compat_net_fd_dup(descriptor);
        if (command == F_GETFL)
            return compat_net_fd_is_nonblock(descriptor) ? (O_RDWR | O_NONBLOCK) : O_RDWR;
        if (command == F_SETFL) {
            va_start(itemList, command);
            val = va_arg(itemList, int);
            va_end(itemList);
            compat_net_fd_set_nonblock(descriptor, (val & O_NONBLOCK) != 0);
        }
        return 0;
    }
    if (command == F_SETFD) {
        va_list itemList;
        int val;
        va_start(itemList, command);
        val = va_arg(itemList, int);
        va_end(itemList);
        SetHandleInformation(file_ops, HANDLE_FLAG_INHERIT, (val & FD_CLOEXEC) ? 0 : HANDLE_FLAG_INHERIT);
    }
    if (command == F_GETLK) {
        va_list itemList;
        struct flock *info;
        va_start(itemList, command);
        info = va_arg(itemList, struct flock *);
        va_end(itemList);
        info->l_type = F_UNLCK;
    }
    if (command == F_DUPFD)
        return _dup(descriptor);
    if (command == F_SETFL && GetFileType(file_ops) == FILE_TYPE_PIPE) {
        va_list itemList;
        int val;
        DWORD opMode = 0;
        va_start(itemList, command);
        val = va_arg(itemList, int);
        va_end(itemList);
        GetNamedPipeHandleStateA(file_ops, &opMode, NULL, NULL, NULL, NULL, 0);
        opMode = (opMode & PIPE_READMODE_MESSAGE) | ((val & O_NONBLOCK) ? PIPE_NOWAIT : PIPE_WAIT);
        SetNamedPipeHandleState(file_ops, &opMode, NULL, NULL);
    }
    return 0;
}

int flock(int descriptor, int operation)
{
    HANDLE file_ops = winHandle(descriptor);
    OVERLAPPED pos = {0};
    DWORD flagSet = 0;
    if (file_ops == INVALID_HANDLE_VALUE)
        return -1;
    pos.OffsetHigh = LOCK_OFFSET;
    if (operation & LOCK_UN) {
        UnlockFileEx(file_ops, 0, 1, 0, &pos);
        return 0;
    }
    if (operation & LOCK_EX)
        flagSet |= LOCKFILE_EXCLUSIVE_LOCK;
    if (operation & LOCK_NB)
        flagSet |= LOCKFILE_FAIL_IMMEDIATELY;
    if (!LockFileEx(file_ops, flagSet, 0, 1, 0, &pos)) {
        errno = EWOULDBLOCK;
        return -1;
    }
    return 0;
}

int fsync(int descriptor)
{
    return _commit(descriptor);
}

int fdatasync(int descriptor)
{
    return _commit(descriptor);
}

int fchmod(int descriptor, int mode)
{
    (void) descriptor;
    (void) mode;
    return 0;
}

int posix_fallocate(int descriptor, long long offset, long long length)
{
    long long endPos = offset + length;
    if (_filelengthi64(descriptor) >= endPos)
        return 0;
    return _chsize_s(descriptor, endPos);
}
