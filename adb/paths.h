#ifndef ADB_PATHS_H
#define ADB_PATHS_H

#include <windows.h>
#include <stdio.h>
#include <string.h>

#define PATH_LEN 1024

static char run_dir[PATH_LEN];
static char image_root[PATH_LEN];

static void init_paths(void)
{
    char value[PATH_LEN];
    char *p;
    GetModuleFileNameA(NULL, run_dir, sizeof(run_dir));
    p = strrchr(run_dir, '\\');
    if (p)
        *p = 0;
    if (!GetEnvironmentVariableA("COMPAT_ROOT", value, sizeof(value)))
        snprintf(value, sizeof(value), "%s\\..\\..\\image", run_dir);
    if (!GetFullPathNameA(value, sizeof(image_root), image_root, NULL))
        snprintf(image_root, sizeof(image_root), "%s", value);
    p = image_root + strlen(image_root);
    if (p > image_root && p[-1] == '\\')
        p[-1] = 0;
}

static void power_request(const char *kind)
{
    char name[64];
    HANDLE event;
    snprintf(name, sizeof(name), "Local\\AndroidPort.%s", kind);
    event = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
    if (event) {
        SetEvent(event);
        CloseHandle(event);
    }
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
        if (memchr(start, ':', size) || memchr(start, '\\', size) || start[size - 1] == '.' || start[size - 1] == ' ')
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
    char *p;
    size_t base = strlen(image_root);
    snprintf(out, size, "%s%s", image_root, strcmp(path, "/") ? path : "");
    for (p = out + (base < size ? base : 0); *p; p++) {
        if (*p == '/')
            *p = '\\';
    }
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
