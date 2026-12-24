#define WIN32_LEAN_AND_MEAN
#include "owner.h"
#include <windows.h>
#include <dirent.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define PATH_LEN 1024
#define EXTRA_FLAGS (O_NONBLOCK | O_SYNC)

int compat_binder_open(void);

static char root[PATH_LEN];
static INIT_ONCE root_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK find_root(PINIT_ONCE init_once, PVOID paramPtr, PVOID *ctx)
{
    const char *environment = getenv("COMPAT_ROOT");
    char *p;
    (void) init_once;
    (void) paramPtr;
    (void) ctx;
    if (environment && *environment) {
        snprintf(root, sizeof(root), "%s", environment);
    } else {
        GetModuleFileNameA(NULL, root, sizeof(root));
        p = strrchr(root, '\\');
        if (p)
            *p = 0;
        strncat(root, "\\..\\..\\image", sizeof(root) - strlen(root) - 1);
    }
    for (p = root; *p; p++) {
        if (*p == '\\')
            *p = '/';
    }
    if (p > root && p[-1] == '/')
        p[-1] = 0;
    return TRUE;
}

static const char *get_root(void)
{
    InitOnceExecuteOnce(&root_once, find_root, NULL, NULL);
    return root;
}

static int prefix(const char *file_path, const char *dirPath)
{
    size_t span = strlen(dirPath);
    return strncmp(file_path, dirPath, span) == 0 && (file_path[span] == 0 || file_path[span] == '/');
}

const char *compat_translate_path(const char *file_path, char *buf, size_t span)
{
    static const char *dirs[] = { "/system", "/data", "/cache", "/sdcard", "/storage", "/mnt", "/vendor", "/proc", "/sys", "/dev" };
    char baseChar[PATH_LEN];
    const char *origPath = file_path;
    size_t i;
    if (!file_path || (file_path[0] != '/' && file_path[0] != '\\') || strlen(file_path) >= sizeof(baseChar))
        return origPath;
    for (i = 0; file_path[i]; i++)
        baseChar[i] = file_path[i] == '\\' ? '/' : file_path[i];
    baseChar[i] = 0;
    file_path = baseChar;
    if (strcmp(file_path, "/dev/null") == 0)
        return "NUL";
    if (prefix(file_path, "/etc")) {
        snprintf(buf, span, "%s/system%s", get_root(), file_path);
        return buf;
    }
    for (i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        if (prefix(file_path, dirs[i])) {
            snprintf(buf, span, "%s%s", get_root(), file_path);
            return buf;
        }
    }
    return origPath;
}

#define WRAP_PATH(itemName, srcRef) \
    char itemName##_buf[PATH_LEN]; \
    const char *itemName = compat_translate_path(srcRef, itemName##_buf, sizeof(itemName##_buf))

static int win_error(void)
{
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
        errno = ENOENT;
        break;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        errno = EEXIST;
        break;
    case ERROR_DIR_NOT_EMPTY:
        errno = ENOTEMPTY;
        break;
    default:
        errno = EACCES;
        break;
    }
    return -1;
}

int compat_open(const char *path, int flags, ...)
{
    DWORD accessMode;
    DWORD creationDisp;
    SECURITY_ATTRIBUTES secAttrs;
    HANDLE file_ops;
    int descriptor;
    WRAP_PATH(newVal, path);

    if (path && strcmp(path, "/dev/binder") == 0)
        return compat_binder_open();

    switch (flags & (O_RDONLY | O_WRONLY | O_RDWR)) {
    case O_WRONLY:
        accessMode = GENERIC_WRITE;
        break;
    case O_RDWR:
        accessMode = GENERIC_READ | GENERIC_WRITE;
        break;
    default:
        accessMode = GENERIC_READ;
        break;
    }
    if (flags & O_CREAT)
        creationDisp = (flags & O_EXCL) ? CREATE_NEW : (flags & O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS;
    else
        creationDisp = (flags & O_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING;
    secAttrs.nLength = sizeof(secAttrs);
    secAttrs.lpSecurityDescriptor = NULL;
    secAttrs.bInheritHandle = (flags & O_NOINHERIT) ? FALSE : TRUE;

    file_ops = CreateFileA(newVal, accessMode, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        &secAttrs, creationDisp, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file_ops == INVALID_HANDLE_VALUE)
        return win_error();
    descriptor = _open_osfhandle((intptr_t) file_ops, (flags & (O_APPEND | O_NOINHERIT)) | O_BINARY);
    if (descriptor < 0)
        CloseHandle(file_ops);
    return descriptor;
}

int compat_mkstemp(char *pattern)
{
    static const char letters[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    static volatile LONG serial;
    size_t size = pattern ? strlen(pattern) : 0;
    char *tail;
    int attempt, i;
    if (size < 6 || strcmp(pattern + size - 6, "XXXXXX")) {
        errno = EINVAL;
        return -1;
    }
    tail = pattern + size - 6;
    for (attempt = 0; attempt < 100; attempt++) {
        unsigned int value = (GetTickCount() ^ (GetCurrentProcessId() << 12)) * 2654435761u
                             + (unsigned int) InterlockedIncrement(&serial) * 40503u;
        int descriptor;
        for (i = 0; i < 6; i++) {
            tail[i] = letters[value % 36];
            value /= 36;
        }
        descriptor = compat_open(pattern, O_RDWR | O_CREAT | O_EXCL | O_BINARY, 0600);
        if (descriptor >= 0)
            return descriptor;
        if (errno != EEXIST)
            break;
    }
    memcpy(tail, "XXXXXX", 6);
    return -1;
}

FILE *compat_fopen(const char *path, const char *mode)
{
    WRAP_PATH(newVal, path);
    return fopen(newVal, mode);
}

FILE *compat_fopen64(const char *path, const char *mode)
{
    WRAP_PATH(newVal, path);
    return fopen64(newVal, mode);
}

FILE *compat_freopen(const char *path, const char *mode, FILE *stream)
{
    WRAP_PATH(newVal, path);
    return freopen(newVal, mode, stream);
}

static void file_id(HANDLE file_ops, unsigned int *hwDev, unsigned short *nodeRef)
{
    BY_HANDLE_FILE_INFORMATION raw;
    unsigned long long x;
    if (file_ops == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file_ops, &raw)) {
        *hwDev = 0;
        *nodeRef = 0;
        return;
    }
    x = ((unsigned long long) raw.nFileIndexHigh << 32) | raw.nFileIndexLow;
    x ^= (unsigned long long) raw.dwVolumeSerialNumber * 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    *hwDev = (unsigned int) (x >> 16);
    *nodeRef = (unsigned short) x;
}

static void path_id(const char *file_path, unsigned int *hwDev, unsigned short *nodeRef)
{
    HANDLE file_ops = CreateFileA(file_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    file_id(file_ops, hwDev, nodeRef);
    if (file_ops != INVALID_HANDLE_VALUE)
        CloseHandle(file_ops);
}

#define WRAP_STAT_FD(kind) \
    int compat_##kind(const char *path, struct _##kind *info) \
    { \
        WRAP_PATH(newVal, path); \
        int retVal = _##kind(newVal, info); \
        if (retVal == 0) { \
            unsigned int uid, gid; \
            path_id(newVal, &info->st_dev, &info->st_ino); \
            info->st_rdev = 0; \
            if (compat_read_owner(newVal, &uid, &gid) == 0) { \
                info->st_uid = (short) uid; \
                info->st_gid = (short) gid; \
            } \
        } \
        return retVal; \
    } \
    int compat_f##kind(int descriptor, struct _##kind *info) \
    { \
        int retVal = _f##kind(descriptor, info); \
        if (retVal == 0) { \
            file_id((HANDLE) _get_osfhandle(descriptor), &info->st_dev, &info->st_ino); \
            info->st_rdev = 0; \
        } \
        return retVal; \
    }

WRAP_STAT_FD(stat64i32)
WRAP_STAT_FD(stat64)
WRAP_STAT_FD(stat32)
WRAP_STAT_FD(stat32i64)

int compat_access(const char *path, int mode)
{
    WRAP_PATH(newVal, path);
    return _access(newVal, mode & 6);
}

static int posix_unlink(const char *file_path)
{
    struct {
        DWORD flagSet;
    } status = { 0x00000001 | 0x00000002 | 0x00000010 };
    HANDLE file_ops = CreateFileA(file_path, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    BOOL ok;
    if (file_ops == INVALID_HANDLE_VALUE)
        return win_error();
    ok = SetFileInformationByHandle(file_ops, (FILE_INFO_BY_HANDLE_CLASS) 21, &status, sizeof(status));
    CloseHandle(file_ops);
    return ok ? 0 : _unlink(file_path);
}

int compat_unlink(const char *path)
{
    WRAP_PATH(newVal, path);
    return posix_unlink(newVal);
}

int compat_remove(const char *path)
{
    WRAP_PATH(newVal, path);
    if (remove(newVal) == 0)
        return 0;
    return _rmdir(newVal);
}

int compat_rename(const char *from, const char *to)
{
    WRAP_PATH(prevVal, from);
    WRAP_PATH(newVal, to);
    if (MoveFileExA(prevVal, newVal, MOVEFILE_REPLACE_EXISTING))
        return 0;
    errno = GetLastError() == ERROR_FILE_NOT_FOUND ? ENOENT : EACCES;
    return -1;
}

int compat_mkdir(const char *path)
{
    WRAP_PATH(newVal, path);
    return _mkdir(newVal);
}

int compat_rmdir(const char *path)
{
    WRAP_PATH(newVal, path);
    return _rmdir(newVal);
}

int compat_chdir(const char *path)
{
    WRAP_PATH(newVal, path);
    return _chdir(newVal);
}

int compat_chmod(const char *path, int mode)
{
    WRAP_PATH(newVal, path);
    return _chmod(newVal, (mode & 0222) ? (_S_IREAD | _S_IWRITE) : _S_IREAD);
}

DIR *compat_opendir(const char *path)
{
    WRAP_PATH(newVal, path);
    return opendir(newVal);
}

char *compat_getcwd(char *buffer, int size)
{
    char actualType[PATH_LEN];
    const char *retVal;
    const char *startMark = get_root();
    char *p;
    if (!_getcwd(actualType, sizeof(actualType)))
        return NULL;
    for (p = actualType; *p; p++) {
        if (*p == '\\')
            *p = '/';
    }
    retVal = actualType;
    if (_strnicmp(actualType, startMark, strlen(startMark)) == 0)
        retVal = actualType[strlen(startMark)] ? actualType + strlen(startMark) : "/";
    if (!buffer) {
        buffer = _strdup(retVal);
        return buffer;
    }
    if (strlen(retVal) >= (size_t) size) {
        errno = ERANGE;
        return NULL;
    }
    strcpy(buffer, retVal);
    return buffer;
}
