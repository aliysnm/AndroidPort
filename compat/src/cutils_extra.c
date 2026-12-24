#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <direct.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <cutils/ashmem.h>
#include <cutils/fs.h>
#include <cutils/multiuser.h>
#include <cutils/open_memstream.h>
#include <cutils/sched_policy.h>
#include <cutils/sockets.h>

int fs_prepare_dir(const char *path, mode_t mode, uid_t uid, gid_t gid)
{
    (void) mode;
    (void) uid;
    (void) gid;
    if (_mkdir(path) == 0 || errno == EEXIST)
        return 0;
    return -1;
}

int get_sched_policy(int tid, SchedPolicy *policy)
{
    (void) tid;
    *policy = SP_FOREGROUND;
    return 0;
}

int set_sched_policy(int tid, SchedPolicy policy)
{
    (void) tid;
    (void) policy;
    return 0;
}

userid_t multiuser_get_user_id(uid_t uid)
{
    return uid / MULTIUSER_APP_PER_USER_RANGE;
}

FILE *open_memstream(char **buffer, size_t *size)
{
    (void) buffer;
    (void) size;
    errno = ENOSYS;
    return NULL;
}

void set_process_name(const char *name)
{
    (void) name;
}

bool socket_peer_is_trusted(int descriptor)
{
    (void) descriptor;
    return false;
}
