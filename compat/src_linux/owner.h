#ifndef COMPAT_OWNER_H
#define COMPAT_OWNER_H

#include <sys/types.h>

void compat_read_owner(const char *host, uid_t *uid, gid_t *gid);
void compat_read_fowner(int fd, uid_t *uid, gid_t *gid);
int compat_chown(const char *path, uid_t uid, gid_t gid);
int compat_lchown(const char *path, uid_t uid, gid_t gid);
int compat_fchown(int fd, uid_t uid, gid_t gid);

#endif
