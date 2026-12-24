#ifndef COMPAT_EXT_PWD_H
#define COMPAT_EXT_PWD_H

#include <stddef.h>

struct passwd {
    char *pw_name;
    char *pw_passwd;
    unsigned int pw_uid;
    unsigned int pw_gid;
    char *pw_gecos;
    char *pw_dir;
    char *pw_shell;
};

#ifdef __cplusplus
extern "C" {
#endif

struct passwd *getpwnam(const char *name);

#ifdef __cplusplus
}
#endif

#endif
