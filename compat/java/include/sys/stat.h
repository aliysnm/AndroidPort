#ifndef COMPAT_JAVA_SYS_STAT_H
#define COMPAT_JAVA_SYS_STAT_H

#include_next <sys/stat.h>

#include <time.h>

#undef st_atime
#undef st_mtime
#undef st_ctime

struct compat_stat {
    unsigned long long st_dev;
    unsigned long long st_ino;
    unsigned int st_mode;
    unsigned int st_nlink;
    unsigned int st_uid;
    unsigned int st_gid;
    unsigned long long st_rdev;
    long long st_size;
    long st_blksize;
    long long st_blocks;
    time_t st_atime;
    time_t st_mtime;
    time_t st_ctime;
};

#ifdef __cplusplus
extern "C" {
#endif

int compat_stat(const char *path, struct compat_stat *information);
int compat_fstat(int descriptor, struct compat_stat *information);
int compat_lstat(const char *path, struct compat_stat *information);

#ifdef __cplusplus
}
#endif

#define stat compat_stat
#define fstat compat_fstat
#define lstat compat_lstat

#endif
