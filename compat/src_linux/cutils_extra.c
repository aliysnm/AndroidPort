#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "compat.h"
#include "owner.h"

int fs_prepare_dir(const char *path, mode_t mode, uid_t uid, gid_t gid)
{
    char buf[4096];
    const char *host = compat_translate_path(path, buf, sizeof(buf));
    if (mkdir(host, mode) != 0 && errno != EEXIST)
        return -1;
    chmod(host, mode);
    compat_chown(path, uid, gid);
    return 0;
}

int get_sched_policy(int tid, int *policy)
{
    (void) tid;
    if (policy)
        *policy = 1;
    return 0;
}

int set_sched_policy(int tid, int policy)
{
    (void) tid;
    (void) policy;
    return 0;
}

unsigned int multiuser_get_user_id(uid_t uid)
{
    return (unsigned int) (uid / 100000u);
}

void set_process_name(const char *new_name)
{
    if (new_name)
        prctl(PR_SET_NAME, new_name, 0, 0, 0);
}

bool socket_peer_is_trusted(int fd)
{
    (void) fd;
    return false;
}

int selinux_android_setcontext(uid_t uid, int system_server, const char *seinfo, const char *name)
{
    (void) uid;
    (void) system_server;
    (void) seinfo;
    (void) name;
    return 0;
}

int is_selinux_enabled(void)
{
    return 0;
}

int selinux_android_reload_policy(void)
{
    return 0;
}
