#define _GNU_SOURCE
#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include "compat.h"

static uid_t env_id(const char *name)
{
    const char *v = getenv(name);
    if (!v || !*v)
        return 0;
    return (uid_t) strtoul(v, NULL, 10);
}

uid_t compat_getuid(void)
{
    return env_id("COMPAT_UID");
}

uid_t compat_geteuid(void)
{
    return env_id("COMPAT_UID");
}

gid_t compat_getgid(void)
{
    return (gid_t) env_id("COMPAT_GID");
}

gid_t compat_getegid(void)
{
    return (gid_t) env_id("COMPAT_GID");
}

int compat_setuid(uid_t uid) { (void) uid; return 0; }
int compat_seteuid(uid_t uid) { (void) uid; return 0; }
int compat_setgid(gid_t gid) { (void) gid; return 0; }
int compat_setegid(gid_t gid) { (void) gid; return 0; }
int compat_setreuid(uid_t ruid, uid_t euid) { (void) ruid; (void) euid; return 0; }
int compat_setregid(gid_t rgid, gid_t egid) { (void) rgid; (void) egid; return 0; }
int compat_setresuid(uid_t ruid, uid_t euid, uid_t suid) { (void) ruid; (void) euid; (void) suid; return 0; }
int compat_setresgid(gid_t rgid, gid_t egid, gid_t sgid) { (void) rgid; (void) egid; (void) sgid; return 0; }
int compat_setgroups(size_t size, const gid_t *list) { (void) size; (void) list; return 0; }

int compat_capset(void *header, const void *data)
{
    (void) header;
    (void) data;
    return 0;
}

static int fill_passwd(uid_t uid, const char *name, struct passwd *pwd, char *buf, size_t buflen)
{
    size_t nlen = strlen(name) + 1;
    const char *dir = uid == 0 ? "/" : "/data";
    const char *sh = "/system/bin/sh";
    size_t dlen = strlen(dir) + 1;
    size_t slen = strlen(sh) + 1;
    if (nlen + dlen + slen + 2 > buflen)
        return ERANGE;
    memset(pwd, 0, sizeof(*pwd));
    pwd->pw_name = buf;
    memcpy(buf, name, nlen);
    buf += nlen;
    pwd->pw_passwd = buf;
    *buf++ = 'x';
    *buf++ = 0;
    pwd->pw_uid = uid;
    pwd->pw_gid = (gid_t) uid;
    pwd->pw_gecos = pwd->pw_name;
    pwd->pw_dir = buf;
    memcpy(buf, dir, dlen);
    buf += dlen;
    pwd->pw_shell = buf;
    memcpy(buf, sh, slen);
    return 0;
}

struct passwd *compat_getpwnam(const char *name)
{
    static struct passwd pw;
    static char buf[128];
    uid_t uid = 0;
    if (!name)
        return NULL;
    if (!strcmp(name, "root"))
        uid = 0;
    else if (!strcmp(name, "system"))
        uid = 1000;
    else if (!strcmp(name, "shell"))
        uid = 2000;
    else
        uid = 10000;
    fill_passwd(uid, name, &pw, buf, sizeof(buf));
    return &pw;
}

int compat_getpwnam_r(const char *name, struct passwd *pwd, char *buf, size_t buflen, struct passwd **result)
{
    uid_t uid = 0;
    int err;
    if (!name || !pwd || !buf || !result)
        return EINVAL;
    if (!strcmp(name, "root"))
        uid = 0;
    else if (!strcmp(name, "system"))
        uid = 1000;
    else if (!strcmp(name, "shell"))
        uid = 2000;
    else
        uid = 10000;
    err = fill_passwd(uid, name, pwd, buf, buflen);
    *result = err ? NULL : pwd;
    return err;
}

struct passwd *compat_getpwuid(uid_t uid)
{
    static struct passwd pw;
    static char buf[128];
    char name[32];
    if (uid == 0)
        snprintf(name, sizeof(name), "root");
    else if (uid == 1000)
        snprintf(name, sizeof(name), "system");
    else if (uid == 2000)
        snprintf(name, sizeof(name), "shell");
    else
        snprintf(name, sizeof(name), "u0_a%u", (unsigned int) (uid >= 10000 ? uid - 10000 : uid));
    fill_passwd(uid, name, &pw, buf, sizeof(buf));
    return &pw;
}

int compat_getpwuid_r(uid_t uid, struct passwd *pwd, char *buf, size_t buflen, struct passwd **result)
{
    char name[32];
    int err;
    if (!pwd || !buf || !result)
        return EINVAL;
    if (uid == 0)
        snprintf(name, sizeof(name), "root");
    else if (uid == 1000)
        snprintf(name, sizeof(name), "system");
    else if (uid == 2000)
        snprintf(name, sizeof(name), "shell");
    else
        snprintf(name, sizeof(name), "u0_a%u", (unsigned int) (uid >= 10000 ? uid - 10000 : uid));
    err = fill_passwd(uid, name, pwd, buf, buflen);
    *result = err ? NULL : pwd;
    return err;
}
