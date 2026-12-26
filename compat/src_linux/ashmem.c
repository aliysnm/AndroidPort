#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define ASHMEM_NOT_PURGED 0
#define ASHMEM_IS_UNPINNED 0

static unsigned int ashmem_seq = 0;

int ashmem_create_region(const char *name, size_t size)
{
    int fd = -1;
    const char *label = (name && *name) ? name : "ashmem";
#ifdef SYS_memfd_create
    fd = (int) syscall(SYS_memfd_create, label, MFD_CLOEXEC);
#endif
    if (fd < 0) {
        char path[256];
        unsigned int seq = __atomic_add_fetch(&ashmem_seq, 1, __ATOMIC_RELAXED);
        snprintf(path, sizeof(path), "/tmp/androidport-ashmem-%d-%u", (int) getpid(), seq);
        fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0)
            unlink(path);
    }
    if (fd < 0)
        return -1;
    if (size > 0 && ftruncate(fd, (off_t) size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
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
    struct stat st;
    if (fstat(fd, &st) != 0)
        return -1;
    return (int) st.st_size;
}
