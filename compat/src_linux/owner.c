#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <unistd.h>
#include "compat.h"
#include "owner.h"

#define OWNER_ATTR "user.compat.owner"

typedef struct {
    uint32_t uid;
    uint32_t gid;
} OwnerPair;

void compat_read_owner(const char *host, uid_t *uid, gid_t *gid)
{
    OwnerPair pair;
    if (getxattr(host, OWNER_ATTR, &pair, sizeof(pair)) == (ssize_t) sizeof(pair)) {
        *uid = (uid_t) pair.uid;
        *gid = (gid_t) pair.gid;
    } else {
        *uid = 0;
        *gid = 0;
    }
}

void compat_read_fowner(int fd, uid_t *uid, gid_t *gid)
{
    OwnerPair pair;
    if (fgetxattr(fd, OWNER_ATTR, &pair, sizeof(pair)) == (ssize_t) sizeof(pair)) {
        *uid = (uid_t) pair.uid;
        *gid = (gid_t) pair.gid;
    } else {
        *uid = 0;
        *gid = 0;
    }
}

static int store_owner_path(const char *host, uid_t uid, gid_t gid)
{
    OwnerPair pair;
    uid_t cur_uid = 0;
    gid_t cur_gid = 0;
    struct stat st;
    if (stat(host, &st) != 0)
        return -1;
    compat_read_owner(host, &cur_uid, &cur_gid);
    pair.uid = (uid == (uid_t) -1) ? (uint32_t) cur_uid : (uint32_t) uid;
    pair.gid = (gid == (gid_t) -1) ? (uint32_t) cur_gid : (uint32_t) gid;
    if (setxattr(host, OWNER_ATTR, &pair, sizeof(pair), 0) != 0) {
        if (errno == ENOTSUP || errno == EOPNOTSUPP || errno == EPERM || errno == EACCES || errno == EROFS)
            return 0;
        return -1;
    }
    return 0;
}

int compat_chown(const char *path, uid_t uid, gid_t gid)
{
    char buf[4096];
    const char *host = compat_translate_path(path, buf, sizeof(buf));
    return store_owner_path(host, uid, gid);
}

int compat_lchown(const char *path, uid_t uid, gid_t gid)
{
    return compat_chown(path, uid, gid);
}

int compat_fchown(int fd, uid_t uid, gid_t gid)
{
    OwnerPair pair;
    uid_t cur_uid = 0;
    gid_t cur_gid = 0;
    compat_read_fowner(fd, &cur_uid, &cur_gid);
    pair.uid = (uid == (uid_t) -1) ? (uint32_t) cur_uid : (uint32_t) uid;
    pair.gid = (gid == (gid_t) -1) ? (uint32_t) cur_gid : (uint32_t) gid;
    if (fsetxattr(fd, OWNER_ATTR, &pair, sizeof(pair), 0) != 0) {
        if (errno == ENOTSUP || errno == EOPNOTSUPP || errno == EPERM || errno == EACCES || errno == EROFS || errno == EBADF)
            return 0;
        return -1;
    }
    return 0;
}
