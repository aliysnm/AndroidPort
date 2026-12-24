#define WIN32_LEAN_AND_MEAN
#include "owner.h"
#include <windows.h>
#include <io.h>
#include <stdarg.h>
#include <compat_java.h>
#include <sys/select.h>
#include "net_internal.h"

#define PATH_LEN 1024

const char *compat_translate_path(const char *file_path, char *buf, size_t span);

static SRWLOCK cwd_lock = SRWLOCK_INIT;

static int err(int kod)
{
    errno = kod;
    return -1;
}

static HANDLE winHandle(int descriptor)
{
    HANDLE retVal = (HANDLE) _get_osfhandle(descriptor);
    if (retVal == INVALID_HANDLE_VALUE)
        errno = EBADF;
    return retVal;
}

static time_t to_unix_time(FILETIME timeVal)
{
    ULARGE_INTEGER val;
    val.LowPart = timeVal.dwLowDateTime;
    val.HighPart = timeVal.dwHighDateTime;
    if (val.QuadPart < 116444736000000000ULL)
        return 0;
    return (time_t) ((val.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

static int fill_stat(HANDLE file_ops, struct compat_stat *info)
{
    BY_HANDLE_FILE_INFORMATION raw;
    DWORD kind = GetFileType(file_ops);
    memset(info, 0, sizeof(*info));
    info->st_nlink = 1;
    info->st_blksize = 4096;
    if (kind == FILE_TYPE_CHAR) {
        info->st_mode = S_IFCHR | 0666;
        return 0;
    }
    if (kind == FILE_TYPE_PIPE) {
        info->st_mode = S_IFIFO | 0600;
        return 0;
    }
    if (!GetFileInformationByHandle(file_ops, &raw))
        return err(EIO);
    info->st_dev = raw.dwVolumeSerialNumber;
    info->st_ino = ((unsigned long long) raw.nFileIndexHigh << 32) | raw.nFileIndexLow;
    info->st_nlink = raw.nNumberOfLinks;
    if (raw.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        info->st_mode = S_IFDIR | 0771;
        info->st_size = 4096;
    } else {
        info->st_mode = S_IFREG | ((raw.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0444 : 0664);
        info->st_size = ((long long) raw.nFileSizeHigh << 32) | raw.nFileSizeLow;
    }
    info->st_blocks = (info->st_size + 511) / 512;
    info->st_atime = to_unix_time(raw.ftLastAccessTime);
    info->st_mtime = to_unix_time(raw.ftLastWriteTime);
    info->st_ctime = to_unix_time(raw.ftLastWriteTime);
    return 0;
}

int compat_stat(const char *path, struct compat_stat *info)
{
    char buf[PATH_LEN];
    const char *newVal = compat_translate_path(path, buf, sizeof(buf));
    HANDLE file_ops;
    int retVal;
    file_ops = CreateFileA(newVal, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (file_ops == INVALID_HANDLE_VALUE) {
        DWORD kod = GetLastError();
        if (kod == ERROR_FILE_NOT_FOUND || kod == ERROR_PATH_NOT_FOUND || kod == ERROR_INVALID_NAME)
            return err(ENOENT);
        return err(EACCES);
    }
    retVal = fill_stat(file_ops, info);
    CloseHandle(file_ops);
    if (retVal == 0) {
        unsigned int uid, gid;
        if (compat_read_owner(newVal, &uid, &gid) == 0) {
            info->st_uid = uid;
            info->st_gid = gid;
        }
    }
    return retVal;
}

int compat_lstat(const char *path, struct compat_stat *info)
{
    return compat_stat(path, info);
}

int compat_fstat(int descriptor, struct compat_stat *info)
{
    HANDLE file_ops = winHandle(descriptor);
    if (file_ops == INVALID_HANDLE_VALUE)
        return -1;
    return fill_stat(file_ops, info);
}

int inet_pton(int family, const char *text, void *address)
{
    if (family == AF_INET)
        return inet_aton(text, (struct in_addr *) address);
    if (family == AF_INET6) {
        unsigned short groups[8];
        int itemCount = 0;
        int gap = -1;
        const char *p = text;
        uint8_t *waveOut = (uint8_t *) address;
        int i;
        if (p[0] == ':') {
            if (p[1] != ':')
                return 0;
            p += 2;
            gap = 0;
        }
        while (*p) {
            const char *head = p;
            unsigned int val = 0;
            int digits = 0;
            while (digits < 4) {
                char c = *p;
                if (c >= '0' && c <= '9')
                    val = val * 16 + (unsigned) (c - '0');
                else if (c >= 'a' && c <= 'f')
                    val = val * 16 + (unsigned) (c - 'a' + 10);
                else if (c >= 'A' && c <= 'F')
                    val = val * 16 + (unsigned) (c - 'A' + 10);
                else
                    break;
                p++;
                digits++;
            }
            if (*p == '.') {
                struct in_addr ipv4Addr;
                uint32_t v;
                if (itemCount > 6 || !inet_aton(head, &ipv4Addr))
                    return 0;
                v = ntohl(ipv4Addr.s_addr);
                groups[itemCount++] = (unsigned short) (v >> 16);
                groups[itemCount++] = (unsigned short) v;
                break;
            }
            if (!digits || itemCount >= 8)
                return 0;
            groups[itemCount++] = (unsigned short) val;
            if (!*p)
                break;
            if (*p != ':')
                return 0;
            p++;
            if (*p == ':') {
                if (gap >= 0)
                    return 0;
                gap = itemCount;
                p++;
            } else if (!*p) {
                return 0;
            }
        }
        if ((gap < 0 && itemCount != 8) || (gap >= 0 && itemCount > 7))
            return 0;
        memset(waveOut, 0, 16);
        for (i = 0; i < itemCount; i++) {
            int loc = (gap >= 0 && i >= gap) ? 8 - itemCount + i : i;
            waveOut[loc * 2] = (uint8_t) (groups[i] >> 8);
            waveOut[loc * 2 + 1] = (uint8_t) groups[i];
        }
        return 1;
    }
    return err(EAFNOSUPPORT);
}

const char *inet_ntop(int family, const void *address, char *text, socklen_t length)
{
    char textStr[INET6_ADDRSTRLEN];
    const uint8_t *b = (const uint8_t *) address;
    if (family == AF_INET) {
        snprintf(textStr, sizeof(textStr), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    } else if (family == AF_INET6) {
        unsigned int g[8];
        int i, best_start = -1, best_len = 0, head = -1;
        char *p = textStr;
        for (i = 0; i < 8; i++)
            g[i] = ((unsigned) b[i * 2] << 8) | b[i * 2 + 1];
        for (i = 0; i <= 8; i++) {
            if (i < 8 && !g[i]) {
                if (head < 0)
                    head = i;
            } else if (head >= 0) {
                if (i - head > best_len && i - head > 1) {
                    best_start = head;
                    best_len = i - head;
                }
                head = -1;
            }
        }
        *p = 0;
        for (i = 0; i < 8; i++) {
            if (i == best_start) {
                p += sprintf(p, "::");
                i += best_len - 1;
                continue;
            }
            if (i && !(best_start >= 0 && i == best_start + best_len))
                *p++ = ':';
            p += sprintf(p, "%x", g[i]);
        }
    } else {
        errno = EAFNOSUPPORT;
        return NULL;
    }
    if (strlen(textStr) >= (size_t) length) {
        errno = ENOSPC;
        return NULL;
    }
    strcpy(text, textStr);
    return text;
}

static struct addrinfo *make_addrinfo(int is_ipv6, const uint8_t *raw, int kapi, const struct addrinfo *hints)
{
    struct addrinfo *newVal = (struct addrinfo *) calloc(1, sizeof(*newVal) + sizeof(struct sockaddr_in6));
    if (!newVal)
        return NULL;
    newVal->ai_family = is_ipv6 ? AF_INET6 : AF_INET;
    newVal->ai_socktype = hints && hints->ai_socktype ? hints->ai_socktype : SOCK_STREAM;
    newVal->ai_protocol = hints ? hints->ai_protocol : 0;
    newVal->ai_addr = (struct sockaddr *) (newVal + 1);
    if (is_ipv6) {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *) newVal->ai_addr;
        a->sin6_family = AF_INET6;
        a->sin6_port = htons((uint16_t) kapi);
        memcpy(a->sin6_addr.s6_addr, raw, 16);
        newVal->ai_addrlen = sizeof(*a);
    } else {
        struct sockaddr_in *a = (struct sockaddr_in *) newVal->ai_addr;
        a->sin_family = AF_INET;
        a->sin_port = htons((uint16_t) kapi);
        memcpy(&a->sin_addr, raw, 4);
        newVal->ai_addrlen = sizeof(*a);
    }
    return newVal;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **result)
{
    int familyName = hints ? hints->ai_family : AF_UNSPEC;
    int flagSet = hints ? hints->ai_flags : 0;
    uint8_t raw4[4] = { 127, 0, 0, 1 };
    uint8_t raw6[16] = { 0 };
    int is_ipv6 = 0;
    int kapi = service ? atoi(service) : 0;

    raw6[15] = 1;
    if (!node) {
        is_ipv6 = familyName == AF_INET6;
        if (flagSet & AI_PASSIVE) {
            memset(raw4, 0, sizeof(raw4));
            memset(raw6, 0, sizeof(raw6));
        }
    } else if (inet_pton(AF_INET, node, raw4) == 1) {
        is_ipv6 = 0;
    } else if (strchr(node, ':') && inet_pton(AF_INET6, node, raw6) == 1) {
        is_ipv6 = 1;
    } else if (!(flagSet & AI_NUMERICHOST) && (strcmp(node, "localhost") == 0 || strcmp(node, "ip6-localhost") == 0)) {
        is_ipv6 = familyName == AF_INET6 || strcmp(node, "ip6-localhost") == 0;
    } else if (!(flagSet & AI_NUMERICHOST)) {
        CompatAddr arr[16];
        struct addrinfo *first = NULL;
        struct addrinfo **endPos = &first;
        int i;
        int itemCount = compat_net_resolve(node, familyName, arr, 16);
        if (itemCount <= 0)
            return EAI_NONAME;
        for (i = 0; i < itemCount; i++) {
            struct addrinfo *newVal = make_addrinfo(arr[i].familyName == AF_INET6, arr[i].raw, kapi, hints);
            if (!newVal)
                break;
            *endPos = newVal;
            endPos = &newVal->ai_next;
        }
        if (!first)
            return EAI_MEMORY;
        *result = first;
        return 0;
    } else {
        return EAI_NONAME;
    }
    if ((familyName == AF_INET && is_ipv6) || (familyName == AF_INET6 && !is_ipv6))
        return EAI_NONAME;

    *result = make_addrinfo(is_ipv6, is_ipv6 ? raw6 : raw4, kapi, hints);
    return *result ? 0 : EAI_MEMORY;
}

void freeaddrinfo(struct addrinfo *list)
{
    while (list) {
        struct addrinfo *nextItem = list->ai_next;
        free(list);
        list = nextItem;
    }
}

int getnameinfo(const struct sockaddr *address, socklen_t length, char *host, size_t host_length, char *service, size_t service_length, int flags)
{
    uint16_t kapi;
    (void) length;
    if (flags & NI_NAMEREQD)
        return EAI_NONAME;
    if (address->sa_family == AF_INET) {
        const struct sockaddr_in *a = (const struct sockaddr_in *) address;
        if (host && !inet_ntop(AF_INET, &a->sin_addr, host, (socklen_t) host_length))
            return EAI_OVERFLOW;
        kapi = ntohs(a->sin_port);
    } else if (address->sa_family == AF_INET6) {
        const struct sockaddr_in6 *a = (const struct sockaddr_in6 *) address;
        if (host && !inet_ntop(AF_INET6, &a->sin6_addr, host, (socklen_t) host_length))
            return EAI_OVERFLOW;
        kapi = ntohs(a->sin6_port);
    } else {
        return EAI_FAMILY;
    }
    if (service)
        snprintf(service, service_length, "%u", kapi);
    return 0;
}

const char *gai_strerror(int code)
{
    return code == EAI_NONAME ? "No address associated with hostname" : "Name resolution failed";
}

char *if_indextoname(unsigned int index, char *name)
{
    (void) index;
    (void) name;
    errno = ENXIO;
    return NULL;
}

int compat_is_binder_fd(int descriptor);
int compat_binder_ioctl(unsigned int request, void *arg);

int ioctl(int descriptor, int request, ...)
{
    HANDLE file_ops = winHandle(descriptor);
    va_list itemList;
    int *retVal;
    DWORD kind;
    uintptr_t socket_ops;
    if (request == FIONREAD && compat_is_net_fd(descriptor, &socket_ops)) {
        int status;
        va_start(itemList, request);
        retVal = va_arg(itemList, int *);
        va_end(itemList);
        status = compat_net_pending(socket_ops, retVal);
        return status < 0 ? err(-status) : 0;
    }
    if (compat_is_binder_fd(descriptor)) {
        void *arg;
        va_start(itemList, request);
        arg = va_arg(itemList, void *);
        va_end(itemList);
        return compat_binder_ioctl((unsigned int) request, arg);
    }
    if (file_ops == INVALID_HANDLE_VALUE)
        return -1;
    if (request == 0x5411) {
        va_start(itemList, request);
        retVal = va_arg(itemList, int *);
        va_end(itemList);
        *retVal = 0;
        return 0;
    }
    if (request != FIONREAD)
        return err(ENOTTY);
    va_start(itemList, request);
    retVal = va_arg(itemList, int *);
    va_end(itemList);
    kind = GetFileType(file_ops);
    if (kind == FILE_TYPE_DISK) {
        long long currentIdx = _lseeki64(descriptor, 0, SEEK_CUR);
        LARGE_INTEGER span;
        if (currentIdx < 0 || !GetFileSizeEx(file_ops, &span))
            return err(EIO);
        *retVal = span.QuadPart > currentIdx ? (int) (span.QuadPart - currentIdx > 0x7fffffff ? 0x7fffffff : span.QuadPart - currentIdx) : 0;
        return 0;
    }
    if (kind == FILE_TYPE_PIPE) {
        DWORD ready = 0;
        PeekNamedPipe(file_ops, NULL, 0, NULL, &ready, NULL);
        *retVal = (int) ready;
        return 0;
    }
    return err(ENOTTY);
}

int poll(struct pollfd *descriptors, unsigned int count, int timeout)
{
    DWORD startMark = GetTickCount();
    for (;;) {
        int ready = 0;
        unsigned int i;
        for (i = 0; i < count; i++) {
            struct pollfd *p = &descriptors[i];
            HANDLE file_ops;
            uintptr_t socket_ops;
            p->revents = 0;
            if (p->fd < 0)
                continue;
            if (compat_is_net_fd(p->fd, &socket_ops)) {
                p->revents = (short) compat_net_ready(socket_ops, p->events);
                if (p->revents)
                    ready++;
                continue;
            }
            file_ops = (HANDLE) _get_osfhandle(p->fd);
            if (file_ops == INVALID_HANDLE_VALUE) {
                p->revents = POLLNVAL;
            } else if (GetFileType(file_ops) == FILE_TYPE_PIPE) {
                DWORD pending = 0;
                if (PeekNamedPipe(file_ops, NULL, 0, NULL, &pending, NULL)) {
                    if (pending)
                        p->revents = (short) (p->events & POLLIN);
                } else if (GetLastError() == ERROR_BROKEN_PIPE) {
                    p->revents = POLLHUP;
                }
                p->revents |= (short) (p->events & POLLOUT);
            } else {
                p->revents = (short) (p->events & (POLLIN | POLLOUT));
            }
            if (p->revents)
                ready++;
        }
        if (ready || timeout == 0)
            return ready;
        if (timeout > 0 && GetTickCount() - startMark >= (DWORD) timeout)
            return 0;
        Sleep(1);
    }
}

static int userId(const char *itemName, unsigned int uid, struct passwd *entry, struct passwd **result)
{
    entry->pw_name = (char *) itemName;
    entry->pw_passwd = (char *) "";
    entry->pw_uid = uid;
    entry->pw_gid = uid;
    entry->pw_gecos = (char *) "";
    entry->pw_dir = (char *) "/data";
    entry->pw_shell = (char *) "/system/bin/sh";
    *result = entry;
    return 0;
}

struct passwd *getpwnam(const char *name)
{
    static struct passwd record;
    struct passwd *retVal;
    return strcmp(name, "root") == 0 && userId("root", 0, &record, &retVal) == 0 ? retVal : NULL;
}

int getpwnam_r(const char *name, struct passwd *entry, char *buffer, size_t size, struct passwd **result)
{
    (void) buffer;
    (void) size;
    if (strcmp(name, "root") == 0)
        return userId("root", 0, entry, result);
    *result = NULL;
    return ENOENT;
}

int getpwuid_r(unsigned int uid, struct passwd *entry, char *buffer, size_t size, struct passwd **result)
{
    (void) buffer;
    (void) size;
    return userId(uid ? "app" : "root", uid, entry, result);
}

static int disk_info(const char *dirPath, struct statvfs *info)
{
    ULARGE_INTEGER empty, total, allowAll;
    if (!GetDiskFreeSpaceExA(dirPath, &empty, &total, &allowAll))
        return err(ENOENT);
    memset(info, 0, sizeof(*info));
    info->f_bsize = 4096;
    info->f_frsize = 4096;
    info->f_blocks = total.QuadPart / 4096;
    info->f_bfree = allowAll.QuadPart / 4096;
    info->f_bavail = empty.QuadPart / 4096;
    info->f_files = 1u << 20;
    info->f_ffree = 1u << 20;
    info->f_favail = 1u << 20;
    info->f_namemax = 255;
    return 0;
}

int statvfs(const char *path, struct statvfs *information)
{
    char buf[PATH_LEN];
    return disk_info(compat_translate_path(path, buf, sizeof(buf)), information);
}

int fstatvfs(int descriptor, struct statvfs *information)
{
    char buf[PATH_LEN];
    if (winHandle(descriptor) == INVALID_HANDLE_VALUE)
        return -1;
    return disk_info(compat_translate_path("/data", buf, sizeof(buf)), information);
}

int pread64(int descriptor, void *buffer, size_t count, long long offset)
{
    long long prev;
    int retVal = -1;
    AcquireSRWLockExclusive(&cwd_lock);
    prev = _lseeki64(descriptor, 0, SEEK_CUR);
    if (prev >= 0 && _lseeki64(descriptor, offset, SEEK_SET) >= 0) {
        retVal = _read(descriptor, buffer, (unsigned int) count);
        _lseeki64(descriptor, prev, SEEK_SET);
    }
    ReleaseSRWLockExclusive(&cwd_lock);
    return retVal;
}

int pwrite64(int descriptor, const void *buffer, size_t count, long long offset)
{
    long long prev;
    int retVal = -1;
    AcquireSRWLockExclusive(&cwd_lock);
    prev = _lseeki64(descriptor, 0, SEEK_CUR);
    if (prev >= 0 && _lseeki64(descriptor, offset, SEEK_SET) >= 0) {
        retVal = _write(descriptor, buffer, (unsigned int) count);
        _lseeki64(descriptor, prev, SEEK_SET);
    }
    ReleaseSRWLockExclusive(&cwd_lock);
    return retVal;
}

long sendfile(int out, int in, long *offset, size_t count)
{
    char chunk[65536];
    size_t total = 0;
    while (total < count) {
        size_t wanted = count - total < sizeof(chunk) ? count - total : sizeof(chunk);
        int bytesRead = offset ? pread64(in, chunk, wanted, *offset) : _read(in, chunk, (unsigned int) wanted);
        if (bytesRead < 0)
            return total ? (long) total : -1;
        if (!bytesRead)
            break;
        if (_write(out, chunk, (unsigned int) bytesRead) != bytesRead)
            return total ? (long) total : -1;
        if (offset)
            *offset += bytesRead;
        total += (size_t) bytesRead;
    }
    return (long) total;
}

int mincore(void *address, size_t length, unsigned char *vector)
{
    (void) address;
    (void) length;
    (void) vector;
    return err(ENOSYS);
}

long sysconf(int name)
{
    SYSTEM_INFO info;
    MEMORYSTATUSEX memory;
    GetSystemInfo(&info);
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatusEx(&memory);
    switch (name) {
    case _SC_PAGESIZE:
        return (long) info.dwPageSize;
    case _SC_NPROCESSORS_CONF:
    case _SC_NPROCESSORS_ONLN:
        return (long) info.dwNumberOfProcessors;
    case _SC_PHYS_PAGES:
        return (long) (memory.ullTotalPhys / info.dwPageSize);
    case _SC_AVPHYS_PAGES:
        return (long) (memory.ullAvailPhys / info.dwPageSize);
    case _SC_GETPW_R_SIZE_MAX:
    case _SC_GETGR_R_SIZE_MAX:
        return 1024;
    case _SC_OPEN_MAX:
    case _SC_IOV_MAX:
        return 1024;
    case _SC_CLK_TCK:
        return 100;
    case _SC_ARG_MAX:
        return 131072;
    case _SC_LINE_MAX:
        return 2048;
    case _SC_THREAD_STACK_MIN:
        return 16384;
    default:
        errno = EINVAL;
        return -1;
    }
}

int setenv(const char *name, const char *value, int overwrite)
{
    if (!overwrite && getenv(name))
        return 0;
    return _putenv_s(name, value) ? -1 : 0;
}

int unsetenv(const char *name)
{
    return _putenv_s(name, "") ? -1 : 0;
}

char *strsignal(int number)
{
    static __thread char textStr[32];
    snprintf(textStr, sizeof(textStr), "Signal %d", number);
    return textStr;
}

long syscall(long number, ...)
{
    if (number == __NR_gettid)
        return (long) GetCurrentThreadId();
    errno = ENOSYS;
    return -1;
}

int tcgetattr(int descriptor, struct termios *state)
{
    if (!_isatty(descriptor))
        return err(ENOTTY);
    memset(state, 0, sizeof(*state));
    return 0;
}

int tcsetattr(int descriptor, int actions, const struct termios *state)
{
    (void) actions;
    (void) state;
    return _isatty(descriptor) ? 0 : err(ENOTTY);
}

int tcdrain(int descriptor)
{
    (void) descriptor;
    return 0;
}

int tcsendbreak(int descriptor, int duration)
{
    (void) descriptor;
    (void) duration;
    return 0;
}

int select(int count, fd_set *readable, fd_set *writable, fd_set *failed, struct timeval *timeout)
{
    struct pollfd req[FD_SETSIZE];
    int itemCount = 0, ready = 0, ms = -1, i, retVal;
    if (count > FD_SETSIZE)
        count = FD_SETSIZE;
    for (i = 0; i < count; i++) {
        short event = 0;
        if (readable && FD_ISSET(i, readable))
            event |= POLLIN;
        if (writable && FD_ISSET(i, writable))
            event |= POLLOUT;
        if (event || (failed && FD_ISSET(i, failed))) {
            req[itemCount].fd = i;
            req[itemCount].events = event;
            itemCount++;
        }
    }
    if (timeout)
        ms = (int) (timeout->tv_sec * 1000 + (timeout->tv_usec + 999) / 1000);
    retVal = poll(req, (unsigned int) itemCount, ms);
    if (retVal < 0)
        return retVal;
    if (readable)
        FD_ZERO(readable);
    if (writable)
        FD_ZERO(writable);
    if (failed)
        FD_ZERO(failed);
    for (i = 0; i < itemCount; i++) {
        int fd = req[i].fd;
        if (req[i].revents & POLLNVAL)
            return err(EBADF);
        if (readable && (req[i].events & POLLIN) && (req[i].revents & (POLLIN | POLLHUP | POLLERR))) {
            FD_SET(fd, readable);
            ready++;
        }
        if (writable && (req[i].events & POLLOUT) && (req[i].revents & (POLLOUT | POLLERR))) {
            FD_SET(fd, writable);
            ready++;
        }
    }
    return ready;
}
