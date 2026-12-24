#ifndef COMPAT_HARDWARE_LEGACY_POWER_H
#define COMPAT_HARDWARE_LEGACY_POWER_H

#define PARTIAL_WAKE_LOCK 1

#ifdef __cplusplus
extern "C" {
#endif

int acquire_wake_lock(int lock, const char *id);
int release_wake_lock(const char *id);

#ifdef __cplusplus
}
#endif

#endif
