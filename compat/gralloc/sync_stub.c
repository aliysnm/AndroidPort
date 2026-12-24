#include <errno.h>
#include <stddef.h>
#include <unistd.h>
#include <sync/sync.h>

int sync_wait(int fd, int timeout)
{
    (void) fd;
    (void) timeout;
    return 0;
}

int sync_merge(const char *name, int fd1, int fd2)
{
    (void) name;
    (void) fd2;
    return dup(fd1);
}

struct sync_fence_info_data *sync_fence_info(int fd)
{
    (void) fd;
    return NULL;
}

struct sync_pt_info *sync_pt_info(struct sync_fence_info_data *info, struct sync_pt_info *itr)
{
    (void) info;
    (void) itr;
    return NULL;
}

void sync_fence_info_free(struct sync_fence_info_data *info)
{
    (void) info;
}
