#ifndef COMPAT_SELINUX_ANDROID_H
#define COMPAT_SELINUX_ANDROID_H

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

int selinux_android_setcontext(uid_t uid, int system_server, const char *seinfo, const char *name);
int is_selinux_enabled(void);
int selinux_android_reload_policy(void);

#ifdef __cplusplus
}
#endif

#endif
