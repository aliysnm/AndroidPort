#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include "net_internal.h"

#define MAX_WAITERS 10

typedef struct Record {
    int fd;
    struct epoll_event event;
    struct Record *nextItem;
} Record;

typedef struct EpollGroup {
    int fd;
    Record *records;
    struct EpollGroup *nextItem;
} EpollGroup;

static EpollGroup *groups_list;
static SRWLOCK lockObj = SRWLOCK_INIT;
static CONDITION_VARIABLE write_cond = CONDITION_VARIABLE_INIT;
static volatile LONG write_counter;

static int err(int kod)
{
    errno = kod;
    return -1;
}

static EpollGroup *find_group(int fd)
{
    EpollGroup *k;
    for (k = groups_list; k; k = k->nextItem) {
        if (k->fd == fd)
            return k;
    }
    return NULL;
}

static void clear_records(EpollGroup *k)
{
    while (k->records) {
        Record *nextItem = k->records->nextItem;
        free(k->records);
        k->records = nextItem;
    }
}

int epoll_create(int size)
{
    HANDLE empty;
    EpollGroup *k;
    int fd;
    (void) size;
    empty = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    if (empty == INVALID_HANDLE_VALUE)
        return err(ENOMEM);
    fd = _open_osfhandle((intptr_t) empty, O_BINARY);
    if (fd < 0) {
        CloseHandle(empty);
        return -1;
    }
    AcquireSRWLockExclusive(&lockObj);
    k = find_group(fd);
    if (k) {
        clear_records(k);
    } else {
        k = (EpollGroup *) calloc(1, sizeof(*k));
        if (k) {
            k->fd = fd;
            k->nextItem = groups_list;
            groups_list = k;
        }
    }
    ReleaseSRWLockExclusive(&lockObj);
    if (!k) {
        _close(fd);
        return err(ENOMEM);
    }
    return fd;
}

int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event)
{
    EpollGroup *k;
    Record **loc;
    int retVal = 0;
    AcquireSRWLockExclusive(&lockObj);
    k = find_group(epfd);
    if (!k) {
        ReleaseSRWLockExclusive(&lockObj);
        return err(EBADF);
    }
    for (loc = &k->records; *loc && (*loc)->fd != fd; loc = &(*loc)->nextItem)
        ;
    if (op == EPOLL_CTL_ADD) {
        if (*loc) {
            retVal = EEXIST;
        } else {
            Record *newVal = (Record *) calloc(1, sizeof(*newVal));
            if (newVal) {
                newVal->fd = fd;
                newVal->event = *event;
                *loc = newVal;
            } else {
                retVal = ENOMEM;
            }
        }
    } else if (!*loc) {
        retVal = ENOENT;
    } else if (op == EPOLL_CTL_MOD) {
        (*loc)->event = *event;
    } else {
        Record *prevVal = *loc;
        *loc = prevVal->nextItem;
        free(prevVal);
    }
    WakeAllConditionVariable(&write_cond);
    ReleaseSRWLockExclusive(&lockObj);
    return retVal ? err(retVal) : 0;
}

static uint32_t ready_events(int fd, uint32_t wanted)
{
    HANDLE file_ops = (HANDLE) _get_osfhandle(fd);
    uint32_t retVal = 0;
    DWORD pending = 0;
    uintptr_t socket_ops;
    if (file_ops == INVALID_HANDLE_VALUE)
        return 0;
    if (compat_is_net_fd(fd, &socket_ops))
        return (uint32_t) compat_net_ready(socket_ops, (int) wanted) & (wanted | EPOLLERR | EPOLLHUP);
    if (GetFileType(file_ops) != FILE_TYPE_PIPE)
        return wanted & (EPOLLIN | EPOLLOUT);
    if (wanted & EPOLLIN) {
        if (PeekNamedPipe(file_ops, NULL, 0, NULL, &pending, NULL)) {
            if (pending)
                retVal |= EPOLLIN;
        } else if (GetLastError() == ERROR_BROKEN_PIPE) {
            retVal |= EPOLLHUP;
        }
    }
    return retVal | (wanted & EPOLLOUT);
}

int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout)
{
    ULONGLONG endPos = timeout > 0 ? GetTickCount64() + (ULONGLONG) timeout : 0;
    for (;;) {
        LONG prev = write_counter;
        EpollGroup *k;
        Record *record;
        int itemCount = 0;
        DWORD wait_for_log = MAX_WAITERS;
        AcquireSRWLockExclusive(&lockObj);
        k = find_group(epfd);
        if (!k) {
            ReleaseSRWLockExclusive(&lockObj);
            return err(EBADF);
        }
        for (record = k->records; record && itemCount < maxevents; record = record->nextItem) {
            uint32_t wnd_proc = ready_events(record->fd, record->event.events);
            if (wnd_proc) {
                events[itemCount].events = wnd_proc;
                events[itemCount].data = record->event.data;
                itemCount++;
            }
        }
        if (!itemCount && timeout > 0) {
            ULONGLONG currentTime = GetTickCount64();
            if (currentTime >= endPos)
                timeout = 0;
            else if (endPos - currentTime < wait_for_log)
                wait_for_log = (DWORD) (endPos - currentTime);
        }
        if (itemCount || timeout == 0) {
            ReleaseSRWLockExclusive(&lockObj);
            return itemCount;
        }
        if (prev == write_counter)
            SleepConditionVariableSRW(&write_cond, &lockObj, wait_for_log, 0);
        ReleaseSRWLockExclusive(&lockObj);
    }
}

void compat_wake(void)
{
    if (!groups_list)
        return;
    AcquireSRWLockExclusive(&lockObj);
    write_counter++;
    WakeAllConditionVariable(&write_cond);
    ReleaseSRWLockExclusive(&lockObj);
}

int compat_write(int fd, const void *buffer, unsigned int count)
{
    uintptr_t socket_ops;
    int retVal;
    if (compat_is_net_fd(fd, &socket_ops)) {
        retVal = compat_net_send(socket_ops, buffer, count, 0, NULL, 0);
        return retVal < 0 ? err(-retVal) : retVal;
    }
    retVal = _write(fd, buffer, count);
    if (retVal > 0 && groups_list && GetFileType((HANDLE) _get_osfhandle(fd)) == FILE_TYPE_PIPE)
        compat_wake();
    return retVal;
}
