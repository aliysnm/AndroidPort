#ifndef COMPAT_FCNTL_H
#define COMPAT_FCNTL_H

#include_next <fcntl.h>

#ifndef COMPAT_FCNTL_EXTRAS
#define COMPAT_FCNTL_EXTRAS

#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define F_GETLK 5
#define F_SETLK 6
#define F_SETLKW 7

#define FD_CLOEXEC 1

#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2

#define O_NONBLOCK 0x00100000
#define O_SYNC 0x00200000
#define O_NOCTTY 0
#define O_NOFOLLOW 0
#define O_CLOEXEC O_NOINHERIT

struct flock {
    short l_type;
    short l_whence;
    long l_start;
    long l_len;
    int l_pid;
};

#ifdef __cplusplus
extern "C" {
#endif

int fcntl(int descriptor, int command, ...);
int posix_fallocate(int descriptor, long long offset, long long length);

#ifdef __cplusplus
}
#endif

#endif
#endif
