#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <cutils/ashmem.h>

#include <stdlib.h>

typedef struct AshmemRegion {
    DWORD unit;
    unsigned long long ident;
    struct AshmemRegion *nextItem;
} AshmemRegion;

static volatile LONG orderIndex;
static AshmemRegion *free_regions;
static SRWLOCK region_lock = SRWLOCK_INIT;

static int read_file_id(HANDLE file_ops, DWORD *unit, unsigned long long *ident)
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file_ops, &info))
        return 0;
    *unit = info.dwVolumeSerialNumber;
    *ident = ((unsigned long long) info.nFileIndexHigh << 32) | info.nFileIndexLow;
    return 1;
}

static void add_free_region(HANDLE file_ops)
{
    AshmemRegion *field = (AshmemRegion *) malloc(sizeof(*field));
    if (!field || !read_file_id(file_ops, &field->unit, &field->ident)) {
        free(field);
        return;
    }
    AcquireSRWLockExclusive(&region_lock);
    field->nextItem = free_regions;
    free_regions = field;
    ReleaseSRWLockExclusive(&region_lock);
}

int compat_ashmem_unpin(HANDLE file_ops, int for_write)
{
    DWORD unit;
    unsigned long long ident;
    AshmemRegion **loc;
    int found = 0;
    if (!read_file_id(file_ops, &unit, &ident))
        return 0;
    AcquireSRWLockExclusive(&region_lock);
    for (loc = &free_regions; *loc; loc = &(*loc)->nextItem) {
        if ((*loc)->unit == unit && (*loc)->ident == ident) {
            found = 1;
            if (for_write) {
                AshmemRegion *to_remove = *loc;
                *loc = to_remove->nextItem;
                free(to_remove);
            }
            break;
        }
    }
    ReleaseSRWLockExclusive(&region_lock);
    return found;
}

int ashmem_create_region(const char *name, size_t size)
{
    char dirPath[MAX_PATH];
    char file_path[MAX_PATH * 2];
    LARGE_INTEGER span;
    HANDLE file_ops;
    int descriptor;
    (void) name;
    if (!GetTempPathA(sizeof(dirPath), dirPath)) {
        errno = ENOENT;
        return -1;
    }
    snprintf(file_path, sizeof(file_path), "%suyum-ashmem-%lu-%ld", dirPath, GetCurrentProcessId(), InterlockedIncrement(&orderIndex));
    file_ops = CreateFileA(file_path, GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (file_ops == INVALID_HANDLE_VALUE) {
        errno = EACCES;
        return -1;
    }
    span.QuadPart = (LONGLONG) size;
    if (!SetFilePointerEx(file_ops, span, NULL, FILE_BEGIN) || !SetEndOfFile(file_ops)) {
        CloseHandle(file_ops);
        errno = ENOSPC;
        return -1;
    }
    span.QuadPart = 0;
    SetFilePointerEx(file_ops, span, NULL, FILE_BEGIN);
    add_free_region(file_ops);
    descriptor = _open_osfhandle((intptr_t) file_ops, O_BINARY);
    if (descriptor < 0)
        CloseHandle(file_ops);
    return descriptor;
}

int ashmem_set_prot_region(int fd, int prot)
{
    (void) fd;
    (void) prot;
    return 0;
}

int ashmem_pin_region(int fd, size_t offset, size_t len)
{
    (void) fd;
    (void) offset;
    (void) len;
    return ASHMEM_NOT_PURGED;
}

int ashmem_unpin_region(int fd, size_t offset, size_t len)
{
    (void) fd;
    (void) offset;
    (void) len;
    return ASHMEM_IS_UNPINNED;
}

int ashmem_get_size_region(int fd)
{
    LARGE_INTEGER span;
    HANDLE file_ops = (HANDLE) _get_osfhandle(fd);
    if (file_ops == INVALID_HANDLE_VALUE || !GetFileSizeEx(file_ops, &span)) {
        errno = EBADF;
        return -1;
    }
    return (int) span.QuadPart;
}
