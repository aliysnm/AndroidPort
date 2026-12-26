#ifndef ADB_PATHS_H
#define ADB_PATHS_H

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define PATH_LEN 1024

static char run_dir[PATH_LEN];
static char image_root[PATH_LEN];

static void init_paths(void)
{
    char value[PATH_LEN];
    char resolved[PATH_MAX];
    const char *env_run = getenv("ANDROID_RUN");
    const char *env_root = getenv("COMPAT_ROOT");
    char *p;
    ssize_t n;
    if (env_run && *env_run) {
        snprintf(run_dir, sizeof(run_dir), "%s", env_run);
    } else {
        n = readlink("/proc/self/exe", run_dir, sizeof(run_dir) - 1);
        if (n > 0) {
            run_dir[n] = 0;
            p = strrchr(run_dir, '/');
            if (p)
                *p = 0;
        } else {
            snprintf(run_dir, sizeof(run_dir), ".");
        }
    }
    if (env_root && *env_root)
        snprintf(value, sizeof(value), "%s", env_root);
    else
        snprintf(value, sizeof(value), "%s/../../image", run_dir);
    if (realpath(value, resolved))
        snprintf(image_root, sizeof(image_root), "%s", resolved);
    else
        snprintf(image_root, sizeof(image_root), "%s", value);
    p = image_root + strlen(image_root);
    while (p > image_root + 1 && p[-1] == '/')
        *--p = 0;
}

static void power_request(const char *kind)
{
    const char *rt = getenv("ANDROIDPORT_RUNTIME");
    struct sockaddr_un addr;
    char msg[64];
    int sock;
    if (!rt || !*rt)
        rt = "/tmp/androidport";
    sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sock < 0)
        return;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/power.sock", rt);
    if (connect(sock, (struct sockaddr *) &addr, sizeof(addr)) == 0) {
        int len = snprintf(msg, sizeof(msg), "%s\n", kind);
        (void) send(sock, msg, (size_t) len, MSG_NOSIGNAL);
    }
    close(sock);
}

static int under(const char *path, const char *base)
{
    size_t size = strlen(base);
    return !strncmp(path, base, size) && (path[size] == 0 || path[size] == '/');
}

static int top_folder(const char *path)
{
    static const char *const areas[] = { "/system", "/data", "/cache", "/storage", "/mnt", "/proc", "/sys", "/dev" };
    unsigned int i;
    for (i = 0; i < sizeof(areas) / sizeof(areas[0]); i++) {
        if (under(path, areas[i]))
            return 1;
    }
    return 0;
}

static int normalize_path(const char *cwd, const char *path, char *out)
{
    char joined[PATH_LEN * 2];
    char aliased[PATH_LEN];
    const char *p;
    size_t used = 0;
    if (strlen(path) >= PATH_LEN)
        return 0;
    if (path[0] == '/')
        snprintf(joined, sizeof(joined), "%s", path);
    else
        snprintf(joined, sizeof(joined), "%s/%s", cwd, path);
    out[0] = 0;
    for (p = joined; *p;) {
        const char *start;
        size_t size;
        while (*p == '/')
            p++;
        if (!*p)
            break;
        start = p;
        while (*p && *p != '/')
            p++;
        size = (size_t) (p - start);
        if (size == 1 && start[0] == '.')
            continue;
        if (size == 2 && start[0] == '.' && start[1] == '.') {
            while (used && out[--used] != '/')
                ;
            out[used] = 0;
            continue;
        }
        if (memchr(start, ':', size) || memchr(start, '\\', size))
            return 0;
        if (used + size + 2 >= PATH_LEN - 64)
            return 0;
        out[used++] = '/';
        memcpy(out + used, start, size);
        used += size;
        out[used] = 0;
    }
    if (!used)
        strcpy(out, "/");
    if (under(out, "/sdcard")) {
        snprintf(aliased, sizeof(aliased), "/storage/sdcard%s", out + 7);
        strcpy(out, aliased);
    } else if (under(out, "/etc")) {
        snprintf(aliased, sizeof(aliased), "/system%s", out);
        strcpy(out, aliased);
    }
    return !strcmp(out, "/") || top_folder(out);
}

static void host_path(const char *path, char *out, size_t size)
{
    snprintf(out, size, "%s%s", image_root, strcmp(path, "/") ? path : "");
}

static int writable_path(const char *path)
{
    static const char *const areas[] = { "/data/", "/cache/", "/storage/", "/mnt/" };
    unsigned int i;
    for (i = 0; i < sizeof(areas) / sizeof(areas[0]); i++) {
        if (!strncmp(path, areas[i], strlen(areas[i])) && path[strlen(areas[i])])
            return 1;
    }
    return 0;
}

#endif
