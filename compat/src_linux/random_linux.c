#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

static int fill_random(unsigned char *buf, int num)
{
    int got = 0;
    while (got < num) {
        ssize_t n = -1;
#ifdef SYS_getrandom
        n = syscall(SYS_getrandom, buf + got, (size_t) (num - got), 0);
#endif
        if (n < 0 && errno == EINTR)
            continue;
        if (n > 0) {
            got += (int) n;
            continue;
        }
        {
            int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
            if (fd < 0)
                return 0;
            while (got < num) {
                n = read(fd, buf + got, (size_t) (num - got));
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0) {
                    close(fd);
                    return 0;
                }
                got += (int) n;
            }
            close(fd);
        }
    }
    return 1;
}

const void *OBJ_bsearch_ex_(const void *key, const void *base, int num, int size,
                            int (*cmp)(const void *, const void *), int flags)
{
    int low = 0;
    int high = num;
    int pos = 0;
    int cmp_val = 0;
    const char *base_ptr = (const char *) base;
    if (num == 0)
        return NULL;
    while (low < high) {
        pos = (low + high) / 2;
        cmp_val = cmp(key, base_ptr + pos * size);
        if (cmp_val < 0)
            high = pos;
        else if (cmp_val > 0)
            low = pos + 1;
        else
            break;
    }
    if (cmp_val != 0) {
        if (flags & 2)
            return base_ptr + pos * size;
        return NULL;
    }
    if (flags & 1) {
        while (pos > 0 && cmp(key, base_ptr + (pos - 1) * size) == 0)
            pos--;
    }
    return base_ptr + pos * size;
}

int RAND_bytes(unsigned char *buf, int num)
{
    return fill_random(buf, num);
}

int RAND_pseudo_bytes(unsigned char *buf, int num)
{
    return fill_random(buf, num);
}

void RAND_add(const void *buf, int num, double entropy)
{
    (void) buf;
    (void) num;
    (void) entropy;
}

void *UI_OpenSSL(void)
{
    return NULL;
}

int RAND_poll(void)
{
    return 1;
}
