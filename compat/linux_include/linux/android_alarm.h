#ifndef COMPAT_LINUX_ANDROID_ALARM_H
#define COMPAT_LINUX_ANDROID_ALARM_H

#include <time.h>
#include <sys/ioctl.h>

#define ANDROID_ALARM_SET_RTC _IOW('a', 5, struct timespec)

#endif
