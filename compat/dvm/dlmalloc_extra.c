#include <stddef.h>

int dlmalloc_trim(size_t pad)
{
    (void) pad;
    return 0;
}

void dlmalloc_inspect_all(void (*handler)(void *, void *, size_t, void *), void *arg)
{
    (void) handler;
    (void) arg;
}
