#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <unistd.h>
#include "compat.h"
#include "owner.h"

int compat_is_binder_fd(int descriptor);
int compat_binder_open(void);
void compat_binder_close(void);
void *compat_binder_mmap(void *addr, size_t length, int prot, int flags);
int compat_binder_ioctl(unsigned int request, void *arg);

static char root_path[2048];
static char run_path[2048];
static pthread_once_t root_once = PTHREAD_ONCE_INIT;

static void init_root(void)
{
    const char *env = getenv("COMPAT_ROOT");
    char exe[2048];
    ssize_t n;
    n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        char *slash;
        exe[n] = 0;
        slash = strrchr(exe, '/');
        if (slash) {
            *slash = 0;
            snprintf(run_path, sizeof(run_path), "%s", exe);
        }
    }
    if (env && *env) {
        snprintf(root_path, sizeof(root_path), "%s", env);
    } else if (run_path[0]) {
        char combined[2048];
        snprintf(combined, sizeof(combined), "%s/../../image", run_path);
        if (!realpath(combined, root_path))
            snprintf(root_path, sizeof(root_path), "%s", combined);
    } else {
        snprintf(root_path, sizeof(root_path), "./image");
    }
    {
        size_t len = strlen(root_path);
        while (len > 1 && root_path[len - 1] == '/')
            root_path[--len] = 0;
    }
}

const char *compat_runtime_dir(char *out, size_t size)
{
    const char *rt = getenv("ANDROIDPORT_RUNTIME");
    if (!rt || !*rt)
        rt = "/tmp/androidport";
    mkdir(rt, 0700);
    snprintf(out, size, "%s", rt);
    return out;
}

static int has_prefix(const char *path, const char *prefix)
{
    size_t len = strlen(prefix);
    return !strncmp(path, prefix, len) && (path[len] == 0 || path[len] == '/');
}

const char *compat_translate_path(const char *path, char *out, size_t size)
{
    char norm[2048];
    size_t i;
    pthread_once(&root_once, init_root);
    if (!path || !*path)
        return path;
    for (i = 0; path[i] && i + 1 < sizeof(norm); i++)
        norm[i] = (path[i] == '\\') ? '/' : path[i];
    norm[i] = 0;
    if (!strcmp(norm, "/dev/null") || !strcmp(norm, "/dev/urandom") || !strcmp(norm, "/dev/random") || !strcmp(norm, "/dev/zero"))
        return path;
    if (!strcmp(norm, "/")) {
        snprintf(out, size, "%s", root_path);
        return out;
    }
    if (has_prefix(norm, "/etc")) {
        snprintf(out, size, "%s/system%s", root_path, norm);
        return out;
    }
    if (has_prefix(norm, "/sdcard")) {
        snprintf(out, size, "%s/storage/sdcard%s", root_path, norm + 7);
        return out;
    }
    if (has_prefix(norm, "/system") || has_prefix(norm, "/data") || has_prefix(norm, "/cache") ||
        has_prefix(norm, "/storage") || has_prefix(norm, "/mnt") || has_prefix(norm, "/vendor") ||
        has_prefix(norm, "/proc") || has_prefix(norm, "/sys") || has_prefix(norm, "/dev") ||
        !strcmp(norm, "/default.prop")) {
        snprintf(out, size, "%s%s", root_path, norm);
        return out;
    }
    return path;
}

int compat_open(const char *path, int flags, ...)
{
    char buf[4096];
    mode_t mode = 0;
    if (path && !strcmp(path, "/dev/binder"))
        return compat_binder_open();
    if (flags & (O_CREAT | O_TMPFILE)) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t) va_arg(ap, int);
        va_end(ap);
        return open(compat_translate_path(path, buf, sizeof(buf)), flags, mode);
    }
    return open(compat_translate_path(path, buf, sizeof(buf)), flags);
}

int compat_open64(const char *path, int flags, ...)
{
    char buf[4096];
    mode_t mode = 0;
    if (path && !strcmp(path, "/dev/binder"))
        return compat_binder_open();
    if (flags & (O_CREAT | O_TMPFILE)) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t) va_arg(ap, int);
        va_end(ap);
        return open64(compat_translate_path(path, buf, sizeof(buf)), flags, mode);
    }
    return open64(compat_translate_path(path, buf, sizeof(buf)), flags);
}

FILE *compat_fopen(const char *path, const char *mode)
{
    char buf[4096];
    return fopen(compat_translate_path(path, buf, sizeof(buf)), mode);
}

FILE *compat_fopen64(const char *path, const char *mode)
{
    char buf[4096];
    return fopen64(compat_translate_path(path, buf, sizeof(buf)), mode);
}

FILE *compat_freopen(const char *path, const char *mode, FILE *stream)
{
    char buf[4096];
    return freopen(compat_translate_path(path, buf, sizeof(buf)), mode, stream);
}

FILE *compat_freopen64(const char *path, const char *mode, FILE *stream)
{
    char buf[4096];
    return freopen64(compat_translate_path(path, buf, sizeof(buf)), mode, stream);
}

int compat_stat(const char *path, struct stat *st)
{
    char buf[4096];
    const char *host = compat_translate_path(path, buf, sizeof(buf));
    int r = stat(host, st);
    if (r == 0 && st)
        compat_read_owner(host, &st->st_uid, &st->st_gid);
    return r;
}

int compat_stat64(const char *path, struct stat64 *st)
{
    char buf[4096];
    const char *host = compat_translate_path(path, buf, sizeof(buf));
    int r = stat64(host, st);
    if (r == 0 && st)
        compat_read_owner(host, &st->st_uid, &st->st_gid);
    return r;
}

int compat_lstat(const char *path, struct stat *st)
{
    char buf[4096];
    const char *host = compat_translate_path(path, buf, sizeof(buf));
    int r = lstat(host, st);
    if (r == 0 && st)
        compat_read_owner(host, &st->st_uid, &st->st_gid);
    return r;
}

int compat_lstat64(const char *path, struct stat64 *st)
{
    char buf[4096];
    const char *host = compat_translate_path(path, buf, sizeof(buf));
    int r = lstat64(host, st);
    if (r == 0 && st)
        compat_read_owner(host, &st->st_uid, &st->st_gid);
    return r;
}

int compat_fstat(int fd, struct stat *st)
{
    int r = fstat(fd, st);
    if (r == 0 && st)
        compat_read_fowner(fd, &st->st_uid, &st->st_gid);
    return r;
}

int compat_fstat64(int fd, struct stat64 *st)
{
    int r = fstat64(fd, st);
    if (r == 0 && st)
        compat_read_fowner(fd, &st->st_uid, &st->st_gid);
    return r;
}

int compat___xstat(int ver, const char *path, struct stat *st)
{
    (void) ver;
    return compat_stat(path, st);
}

int compat___xstat64(int ver, const char *path, struct stat64 *st)
{
    (void) ver;
    return compat_stat64(path, st);
}

int compat___lxstat(int ver, const char *path, struct stat *st)
{
    (void) ver;
    return compat_lstat(path, st);
}

int compat___lxstat64(int ver, const char *path, struct stat64 *st)
{
    (void) ver;
    return compat_lstat64(path, st);
}

int compat___fxstat(int ver, int fd, struct stat *st)
{
    (void) ver;
    return compat_fstat(fd, st);
}

int compat___fxstat64(int ver, int fd, struct stat64 *st)
{
    (void) ver;
    return compat_fstat64(fd, st);
}

int compat_access(const char *path, int mode)
{
    char buf[4096];
    return access(compat_translate_path(path, buf, sizeof(buf)), mode);
}

int compat_unlink(const char *path)
{
    char buf[4096];
    return unlink(compat_translate_path(path, buf, sizeof(buf)));
}

int compat_remove(const char *path)
{
    char buf[4096];
    return remove(compat_translate_path(path, buf, sizeof(buf)));
}

int compat_rename(const char *from, const char *to)
{
    char b1[4096], b2[4096];
    return rename(compat_translate_path(from, b1, sizeof(b1)), compat_translate_path(to, b2, sizeof(b2)));
}

int compat_mkstemp(char *tmpl)
{
    char buf[4096];
    const char *host = compat_translate_path(tmpl, buf, sizeof(buf));
    if (host == tmpl)
        return mkstemp(tmpl);
    {
        char copy[4096];
        int fd;
        size_t tlen = strlen(tmpl);
        size_t clen;
        snprintf(copy, sizeof(copy), "%s", host);
        fd = mkstemp(copy);
        if (fd >= 0 && tlen >= 6) {
            clen = strlen(copy);
            if (clen >= 6)
                memcpy(tmpl + tlen - 6, copy + clen - 6, 6);
        }
        return fd;
    }
}

int compat_mkstemp64(char *tmpl)
{
    return compat_mkstemp(tmpl);
}

int compat_mkdir(const char *path, mode_t mode)
{
    char buf[4096];
    return mkdir(compat_translate_path(path, buf, sizeof(buf)), mode);
}

int compat_rmdir(const char *path)
{
    char buf[4096];
    return rmdir(compat_translate_path(path, buf, sizeof(buf)));
}

int compat_chdir(const char *path)
{
    char buf[4096];
    return chdir(compat_translate_path(path, buf, sizeof(buf)));
}

int compat_chmod(const char *path, mode_t mode)
{
    char buf[4096];
    return chmod(compat_translate_path(path, buf, sizeof(buf)), mode);
}

DIR *compat_opendir(const char *path)
{
    char buf[4096];
    return opendir(compat_translate_path(path, buf, sizeof(buf)));
}

char *compat_getcwd(char *buf, size_t size)
{
    char raw[4096];
    size_t rlen;
    pthread_once(&root_once, init_root);
    if (!getcwd(raw, sizeof(raw)))
        return NULL;
    rlen = strlen(root_path);
    if (rlen && !strncmp(raw, root_path, rlen) && (raw[rlen] == 0 || raw[rlen] == '/')) {
        const char *rel = raw[rlen] ? raw + rlen : "/";
        if (!buf)
            return strdup(rel);
        if (strlen(rel) + 1 > size) {
            errno = ERANGE;
            return NULL;
        }
        strcpy(buf, rel);
        return buf;
    }
    if (!buf)
        return strdup(raw);
    if (strlen(raw) + 1 > size) {
        errno = ERANGE;
        return NULL;
    }
    strcpy(buf, raw);
    return buf;
}

int compat_statvfs(const char *path, struct statvfs *st)
{
    char buf[4096];
    return statvfs(compat_translate_path(path, buf, sizeof(buf)), st);
}

int compat_statvfs64(const char *path, struct statvfs64 *st)
{
    char buf[4096];
    return statvfs64(compat_translate_path(path, buf, sizeof(buf)), st);
}

char *compat_realpath(const char *path, char *resolved)
{
    char buf[4096];
    return realpath(compat_translate_path(path, buf, sizeof(buf)), resolved);
}

int compat_symlink(const char *target, const char *linkpath)
{
    char b2[4096];
    return symlink(target, compat_translate_path(linkpath, b2, sizeof(b2)));
}

ssize_t compat_readlink(const char *path, char *out, size_t bufsiz)
{
    char buf[4096];
    return readlink(compat_translate_path(path, buf, sizeof(buf)), out, bufsiz);
}

void *compat_dlopen(const char *filename, int flags)
{
    char buf[4096];
    void *h;
    if (!filename)
        return dlopen(NULL, flags);
    pthread_once(&root_once, init_root);
    if (filename[0] == '/') {
        const char *base = strrchr(filename, '/');
        if (base && run_path[0]) {
            snprintf(buf, sizeof(buf), "%s/%s", run_path, base + 1);
            h = dlopen(buf, flags);
            if (h)
                return h;
        }
        h = dlopen(compat_translate_path(filename, buf, sizeof(buf)), flags);
        if (h)
            return h;
        if (base)
            return dlopen(base + 1, flags);
    }
    return dlopen(filename, flags);
}

int compat_close(int fd)
{
    if (compat_is_binder_fd(fd))
        compat_binder_close();
    return close(fd);
}

int compat_ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    void *arg;
    va_start(ap, request);
    arg = va_arg(ap, void *);
    va_end(ap);
    if (compat_is_binder_fd(fd))
        return compat_binder_ioctl((unsigned int) request, arg);
    return ioctl(fd, request, arg);
}

void *compat_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
    if (compat_is_binder_fd(fd))
        return compat_binder_mmap(addr, length, prot, flags);
    return mmap(addr, length, prot, flags, fd, offset);
}

void *compat_mmap64(void *addr, size_t length, int prot, int flags, int fd, off64_t offset)
{
    if (compat_is_binder_fd(fd))
        return compat_binder_mmap(addr, length, prot, flags);
    return mmap64(addr, length, prot, flags, fd, offset);
}

static int translate_unix_addr(const struct sockaddr *addr, socklen_t len, struct sockaddr_un *out, socklen_t *out_len)
{
    const struct sockaddr_un *un;
    char rt[256];
    char sdir[300];
    if (!addr || addr->sa_family != AF_UNIX || len <= (socklen_t) offsetof(struct sockaddr_un, sun_path))
        return 0;
    un = (const struct sockaddr_un *) addr;
    if (un->sun_path[0] == 0)
        return 0;
    if (strncmp(un->sun_path, "/dev/socket/", 12) != 0)
        return 0;
    compat_runtime_dir(rt, sizeof(rt));
    snprintf(sdir, sizeof(sdir), "%s/socket", rt);
    mkdir(sdir, 0700);
    memset(out, 0, sizeof(*out));
    out->sun_family = AF_UNIX;
    snprintf(out->sun_path, sizeof(out->sun_path), "%s/%s", sdir, un->sun_path + 12);
    *out_len = (socklen_t) (offsetof(struct sockaddr_un, sun_path) + strlen(out->sun_path) + 1);
    return 1;
}

int compat_bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen)
{
    struct sockaddr_un mapped;
    socklen_t mapped_len = 0;
    if (translate_unix_addr(addr, addrlen, &mapped, &mapped_len)) {
        unlink(mapped.sun_path);
        return bind(sockfd, (const struct sockaddr *) &mapped, mapped_len);
    }
    return bind(sockfd, addr, addrlen);
}

int compat_connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen)
{
    struct sockaddr_un mapped;
    socklen_t mapped_len = 0;
    if (translate_unix_addr(addr, addrlen, &mapped, &mapped_len))
        return connect(sockfd, (const struct sockaddr *) &mapped, mapped_len);
    return connect(sockfd, addr, addrlen);
}
