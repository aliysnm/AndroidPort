#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <io.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>

#define PAGE_SIZE_BYTES 4096u
#define ALLOC_GRANULARITY 65536u
#define LAZY_THRESHOLD (16u * 1024u * 1024u)
#define LAZY_LIMIT 64

#define ANON_MAPPING 0
#define FILE_SHARED 1
#define FILE_PRIVATE 2

typedef struct MapRegion {
    char *baseHandle;
    size_t span;
    int file_ops;
    char *viewRef;
    struct MapRegion *nextItem;
} MapRegion;

int compat_ashmem_unpin(HANDLE file_ops, int for_write);
int compat_is_binder_fd(int descriptor);
void compat_binder_map(void *baseHandle, size_t span);

static MapRegion *regions;
static SRWLOCK lockObj = SRWLOCK_INIT;

static struct {
    char *volatile baseHandle;
    volatile size_t span;
} lazy_maps[LAZY_LIMIT];
static int lazy_installed;

static LONG CALLBACK lazy_fault_handler(EXCEPTION_POINTERS *info)
{
    const EXCEPTION_RECORD *record = info->ExceptionRecord;
    char *addr;
    int i;
    if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record->NumberParameters < 2)
        return EXCEPTION_CONTINUE_SEARCH;
    addr = (char *) record->ExceptionInformation[1];
    for (i = 0; i < LAZY_LIMIT; i++) {
        char *baseHandle = lazy_maps[i].baseHandle;
        size_t span = lazy_maps[i].span;
        DWORD err;
        MEMORY_BASIC_INFORMATION status;
        char *chunk;
        size_t dataLen;
        LONG retVal = EXCEPTION_CONTINUE_SEARCH;
        if (!baseHandle || addr < baseHandle || addr >= baseHandle + span)
            continue;
        err = GetLastError();
        chunk = (char *) ((uintptr_t) addr & ~(uintptr_t) (ALLOC_GRANULARITY - 1));
        dataLen = (size_t) (baseHandle + span - chunk) < ALLOC_GRANULARITY ? (size_t) (baseHandle + span - chunk) : ALLOC_GRANULARITY;
        if (VirtualQuery(chunk, &status, sizeof(status)) && status.State == MEM_RESERVE && status.RegionSize >= dataLen) {
            if (VirtualAlloc(chunk, dataLen, MEM_COMMIT, PAGE_READWRITE))
                retVal = EXCEPTION_CONTINUE_EXECUTION;
        } else {
            chunk = (char *) ((uintptr_t) addr & ~(uintptr_t) (PAGE_SIZE_BYTES - 1));
            if (VirtualQuery(chunk, &status, sizeof(status))) {
                if (status.State == MEM_RESERVE) {
                    if (VirtualAlloc(chunk, PAGE_SIZE_BYTES, MEM_COMMIT, PAGE_READWRITE))
                        retVal = EXCEPTION_CONTINUE_EXECUTION;
                } else if (status.State == MEM_COMMIT && status.Protect == PAGE_READWRITE) {
                    retVal = EXCEPTION_CONTINUE_EXECUTION;
                }
            }
        }
        SetLastError(err);
        return retVal;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static int lazy_add(char *baseHandle, size_t span)
{
    int i;
    if (!lazy_installed) {
        if (!AddVectoredExceptionHandler(1, lazy_fault_handler))
            return 0;
        lazy_installed = 1;
    }
    for (i = 0; i < LAZY_LIMIT; i++) {
        if (!lazy_maps[i].baseHandle) {
            lazy_maps[i].span = span;
            lazy_maps[i].baseHandle = baseHandle;
            return 1;
        }
    }
    return 0;
}

static void lazy_remove(const char *addr, size_t span)
{
    int i;
    for (i = 0; i < LAZY_LIMIT; i++) {
        char *baseHandle = lazy_maps[i].baseHandle;
        if (baseHandle && addr <= baseHandle && addr + span >= baseHandle + lazy_maps[i].span)
            lazy_maps[i].baseHandle = NULL;
    }
}

static size_t align_size(size_t dataLen)
{
    return (dataLen + PAGE_SIZE_BYTES - 1) & ~(size_t) (PAGE_SIZE_BYTES - 1);
}

static DWORD winProtect(int protection)
{
    if (protection & PROT_EXEC)
        return (protection & PROT_WRITE) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    if (protection & PROT_WRITE)
        return PAGE_READWRITE;
    if (protection & PROT_READ)
        return PAGE_READONLY;
    return PAGE_NOACCESS;
}

static MapRegion **find_obj(const char *addr)
{
    MapRegion **loc;
    for (loc = &regions; *loc; loc = &(*loc)->nextItem) {
        if (addr >= (*loc)->baseHandle && addr < (*loc)->baseHandle + (*loc)->span)
            return loc;
    }
    return NULL;
}

static int append_buf(char *baseHandle, size_t span, int file_ops, char *viewRef)
{
    MapRegion *newVal = (MapRegion *) malloc(sizeof(*newVal));
    if (!newVal)
        return 0;
    newVal->baseHandle = baseHandle;
    newVal->span = span;
    newVal->file_ops = file_ops;
    newVal->viewRef = viewRef;
    newVal->nextItem = regions;
    regions = newVal;
    return 1;
}

static void *map_anon(char *addr, size_t span, int protection, int flags)
{
    char *baseHandle;
    MapRegion **loc = addr ? find_obj(addr) : NULL;
    if (loc && !(*loc)->file_ops && addr + span <= (*loc)->baseHandle + (*loc)->span) {
        if (protection == PROT_NONE) {
            VirtualFree(addr, span, MEM_DECOMMIT);
            return addr;
        }
        if (VirtualAlloc(addr, span, MEM_COMMIT, winProtect(protection))) {
            DWORD prevVal;
            VirtualProtect(addr, span, winProtect(protection), &prevVal);
            return addr;
        }
        return MAP_FAILED;
    }
    int currentTime = protection != PROT_NONE && !(span >= LAZY_THRESHOLD && protection == (PROT_READ | PROT_WRITE));
    DWORD kind = currentTime ? MEM_RESERVE | MEM_COMMIT : MEM_RESERVE;
    baseHandle = (char *) VirtualAlloc(addr, span, kind, winProtect(protection));
    if (!baseHandle && addr && !(flags & MAP_FIXED))
        baseHandle = (char *) VirtualAlloc(NULL, span, kind, winProtect(protection));
    if (!baseHandle)
        return MAP_FAILED;
    if (!currentTime && protection != PROT_NONE && !lazy_add(baseHandle, span)
        && !VirtualAlloc(baseHandle, span, MEM_COMMIT, winProtect(protection))) {
        VirtualFree(baseHandle, 0, MEM_RELEASE);
        return MAP_FAILED;
    }
    if (!append_buf(baseHandle, span, ANON_MAPPING, baseHandle)) {
        VirtualFree(baseHandle, 0, MEM_RELEASE);
        return MAP_FAILED;
    }
    return baseHandle;
}

static void *map_file(size_t span, size_t dataLen, int protection, int flags, HANDLE file_ops, off_t offset)
{
    int writable = (protection & PROT_WRITE) != 0;
    int privAccess = (flags & MAP_PRIVATE) != 0;
    DWORD page = privAccess ? PAGE_WRITECOPY : writable ? PAGE_READWRITE : PAGE_READONLY;
    DWORD accessMode = privAccess ? FILE_MAP_COPY : writable ? FILE_MAP_WRITE : FILE_MAP_READ;
    size_t diff = (size_t) (offset % ALLOC_GRANULARITY);
    unsigned long long head = (unsigned long long) offset - diff;
    unsigned long long endPos = (writable && !privAccess) ? (unsigned long long) offset + dataLen : 0;
    HANDLE opt_map;
    char *viewRef;
    DWORD prevVal;
    opt_map = CreateFileMappingA(file_ops, NULL, page, (DWORD) (endPos >> 32), (DWORD) endPos, NULL);
    if (!opt_map) {
        errno = EACCES;
        return MAP_FAILED;
    }
    viewRef = (char *) MapViewOfFile(opt_map, accessMode, (DWORD) (head >> 32), (DWORD) head, dataLen + diff);
    CloseHandle(opt_map);
    if (!viewRef) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    if (privAccess && !writable)
        VirtualProtect(viewRef, dataLen + diff, PAGE_READONLY, &prevVal);
    if (!append_buf(viewRef + diff, span, privAccess ? FILE_PRIVATE : FILE_SHARED, viewRef)) {
        UnmapViewOfFile(viewRef);
        return MAP_FAILED;
    }
    return viewRef + diff;
}

void *mmap(void *address, size_t length, int protection, int flags, int fd, off_t offset)
{
    void *retVal;
    HANDLE file_ops = INVALID_HANDLE_VALUE;
    int is_anon = (flags & MAP_ANONYMOUS) || fd < 0;
    if (!length) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (!is_anon && compat_is_binder_fd(fd)) {
        AcquireSRWLockExclusive(&lockObj);
        retVal = map_anon(NULL, align_size(length), PROT_READ | PROT_WRITE, 0);
        ReleaseSRWLockExclusive(&lockObj);
        if (retVal != MAP_FAILED)
            compat_binder_map(retVal, align_size(length));
        return retVal;
    }
    if (!is_anon) {
        file_ops = (HANDLE) _get_osfhandle(fd);
        if (file_ops == INVALID_HANDLE_VALUE) {
            errno = EBADF;
            return MAP_FAILED;
        }
        is_anon = GetFileType(file_ops) == FILE_TYPE_CHAR;
        if (!is_anon && compat_ashmem_unpin(file_ops, !(flags & MAP_PRIVATE)) && (flags & MAP_PRIVATE))
            is_anon = 1;
    }
    AcquireSRWLockExclusive(&lockObj);
    if (is_anon)
        retVal = map_anon((char *) address, align_size(length), protection, flags);
    else
        retVal = map_file(align_size(length), length, protection, flags, file_ops, offset);
    ReleaseSRWLockExclusive(&lockObj);
    if (retVal == MAP_FAILED && errno == 0)
        errno = ENOMEM;
    return retVal;
}

int munmap(void *address, size_t length)
{
    char *addr = (char *) address;
    size_t remaining = align_size(length);
    AcquireSRWLockExclusive(&lockObj);
    while (remaining) {
        MapRegion **loc = find_obj(addr);
        MapRegion *region;
        size_t chunk;
        if (!loc)
            break;
        region = *loc;
        chunk = (size_t) (region->baseHandle + region->span - addr);
        if (chunk > remaining)
            chunk = remaining;
        if (addr == region->baseHandle && chunk == region->span) {
            if (region->file_ops) {
                UnmapViewOfFile(region->viewRef);
            } else {
                lazy_remove(region->baseHandle, region->span);
                VirtualFree(region->baseHandle, 0, MEM_RELEASE);
            }
            *loc = region->nextItem;
            free(region);
        } else if (!region->file_ops) {
            VirtualFree(addr, chunk, MEM_DECOMMIT);
        }
        addr += chunk;
        remaining -= chunk;
    }
    ReleaseSRWLockExclusive(&lockObj);
    return 0;
}

static DWORD region_protect(const char *addr, int protection)
{
    MapRegion **loc;
    int privAccess = 0;
    AcquireSRWLockShared(&lockObj);
    loc = find_obj(addr);
    if (loc)
        privAccess = (*loc)->file_ops == FILE_PRIVATE;
    ReleaseSRWLockShared(&lockObj);
    if (privAccess && (protection & PROT_WRITE))
        return PAGE_WRITECOPY;
    return winProtect(protection);
}

int mprotect(void *address, size_t length, int protection)
{
    char *addr = (char *) address;
    size_t remaining = align_size(length);
    DWORD wanted = region_protect(addr, protection);
    if (protection == PROT_NONE)
        lazy_remove(addr, remaining);
    while (remaining) {
        MEMORY_BASIC_INFORMATION info;
        size_t chunk;
        DWORD prevVal;
        if (!VirtualQuery(addr, &info, sizeof(info))) {
            errno = ENOMEM;
            return -1;
        }
        chunk = info.RegionSize < remaining ? info.RegionSize : remaining;
        if (info.State == MEM_RESERVE) {
            if (wanted != PAGE_NOACCESS && !VirtualAlloc(addr, chunk, MEM_COMMIT, wanted)) {
                errno = ENOMEM;
                return -1;
            }
        } else if (!VirtualProtect(addr, chunk, wanted, &prevVal)) {
            errno = ENOMEM;
            return -1;
        }
        addr += chunk;
        remaining -= chunk;
    }
    return 0;
}

int madvise(void *address, size_t length, int advice)
{
    char *addr = (char *) address;
    size_t remaining = align_size(length);
    if (advice != MADV_DONTNEED)
        return 0;
    while (remaining) {
        MEMORY_BASIC_INFORMATION info;
        size_t chunk;
        if (!VirtualQuery(addr, &info, sizeof(info))) {
            errno = ENOMEM;
            return -1;
        }
        chunk = info.RegionSize < remaining ? info.RegionSize : remaining;
        if (info.State == MEM_COMMIT && info.Type == MEM_PRIVATE) {
            VirtualFree(addr, chunk, MEM_DECOMMIT);
            if (!VirtualAlloc(addr, chunk, MEM_COMMIT, info.Protect)) {
                errno = ENOMEM;
                return -1;
            }
        }
        addr += chunk;
        remaining -= chunk;
    }
    return 0;
}

int msync(void *address, size_t length, int flags)
{
    (void) flags;
    if (!FlushViewOfFile(address, length)) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int mlock(const void *address, size_t length)
{
    (void) address;
    (void) length;
    return 0;
}

int munlock(const void *address, size_t length)
{
    (void) address;
    (void) length;
    return 0;
}
