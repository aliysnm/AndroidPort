#ifndef COMPAT_BIONIC_TIME_H
#define COMPAT_BIONIC_TIME_H

#include <time.h>
#include <sys/types.h>

struct bionic_tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
    long tm_gmtoff;
    const char* tm_zone;
};

#define tm bionic_tm

struct strftime_locale {
    const char* mon[12];
    const char* month[12];
    const char* standalone_month[12];
    const char* wday[7];
    const char* weekday[7];
    const char* X_fmt;
    const char* x_fmt;
    const char* c_fmt;
    const char* am;
    const char* pm;
    const char* date_fmt;
};

#ifdef __cplusplus
extern "C" {
#endif

time_t mktime_tz(struct tm* const, const char*);
void localtime_tz(const time_t* const, struct tm*, const char*);
size_t strftime_tz(char*, size_t, const char*, const struct tm*, const struct strftime_locale*);

#ifdef __cplusplus
}
#endif

#endif
