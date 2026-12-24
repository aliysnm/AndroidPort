#ifndef COMPAT_GRP_H
#define COMPAT_GRP_H

#include <stddef.h>

struct group {
    char *gr_name;
    char *gr_passwd;
    unsigned int gr_gid;
    char **gr_mem;
};

#ifdef __cplusplus
extern "C" {
#endif

int setgroups(size_t count, const unsigned int *list);
struct group *getgrnam(const char *name);

#ifdef __cplusplus
}
#endif

#endif
