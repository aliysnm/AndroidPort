#include <windows.h>
#include <errno.h>
#include <io.h>
#include <stdint.h>
#include <string.h>

#include "owner.h"

#define ADS_STREAM ":compat.owner"
#define PATH_LIMIT 1200

extern const char *compat_translate_path(const char *file_path, char *buf, size_t span);

static HANDLE open_ads_stream(const char *file_path, DWORD accessMode, DWORD opMode)
{
    char ioStream[PATH_LIMIT];
    size_t n = strlen(file_path);
    while (n > 3 && (file_path[n - 1] == '/' || file_path[n - 1] == '\\'))
        n--;
    if (n < 3 || n + sizeof(ADS_STREAM) > sizeof(ioStream))
        return INVALID_HANDLE_VALUE;
    memcpy(ioStream, file_path, n);
    strcpy(ioStream + n, ADS_STREAM);
    return CreateFileA(ioStream, accessMode, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, opMode,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

int compat_read_owner(const char *file_path, unsigned int *uid, unsigned int *gid)
{
    unsigned int payload[2];
    DWORD bytesRead = 0;
    HANDLE ioStream = open_ads_stream(file_path, GENERIC_READ, OPEN_EXISTING);
    if (ioStream == INVALID_HANDLE_VALUE)
        return -1;
    if (!ReadFile(ioStream, payload, sizeof(payload), &bytesRead, NULL) || bytesRead != sizeof(payload)) {
        CloseHandle(ioStream);
        return -1;
    }
    CloseHandle(ioStream);
    *uid = payload[0];
    *gid = payload[1];
    return 0;
}

static void write_owner(const char *file_path, unsigned int uid, unsigned int gid)
{
    unsigned int payload[2] = { 0, 0 };
    DWORD written = 0;
    DWORD attrs;
    FILETIME mtime;
    BOOL has_time;
    HANDLE ioStream;
    HANDLE baseClass = CreateFileA(file_path, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (baseClass == INVALID_HANDLE_VALUE)
        return;
    has_time = GetFileTime(baseClass, NULL, NULL, &mtime);
    compat_read_owner(file_path, &payload[0], &payload[1]);
    if (uid != (unsigned int) -1)
        payload[0] = uid;
    if (gid != (unsigned int) -1)
        payload[1] = gid;
    attrs = GetFileAttributesA(file_path);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY))
        SetFileAttributesA(file_path, attrs & ~(DWORD) FILE_ATTRIBUTE_READONLY);
    ioStream = open_ads_stream(file_path, GENERIC_WRITE, CREATE_ALWAYS);
    if (ioStream != INVALID_HANDLE_VALUE) {
        WriteFile(ioStream, payload, sizeof(payload), &written, NULL);
        CloseHandle(ioStream);
    }
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY))
        SetFileAttributesA(file_path, attrs);
    if (has_time)
        SetFileTime(baseClass, NULL, NULL, &mtime);
    CloseHandle(baseClass);
}

int chown(const char *path, unsigned int owner, unsigned int group)
{
    char buf[PATH_LIMIT];
    const char *newVal = compat_translate_path(path, buf, sizeof(buf));
    if (GetFileAttributesA(newVal) == INVALID_FILE_ATTRIBUTES) {
        errno = ENOENT;
        return -1;
    }
    write_owner(newVal, owner, group);
    return 0;
}

int lchown(const char *path, unsigned int owner, unsigned int group)
{
    return chown(path, owner, group);
}

int fchown(int descriptor, unsigned int owner, unsigned int group)
{
    char file_path[PATH_LIMIT];
    HANDLE file_ops = (HANDLE) _get_osfhandle(descriptor);
    DWORD n;
    if (file_ops == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    if (GetFileType(file_ops) == FILE_TYPE_DISK) {
        n = GetFinalPathNameByHandleA(file_ops, file_path, sizeof(file_path), FILE_NAME_NORMALIZED);
        if (n > 0 && n < sizeof(file_path))
            write_owner(file_path, owner, group);
    }
    return 0;
}
