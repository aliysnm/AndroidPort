#ifndef COMPAT_TIME64_H
#define COMPAT_TIME64_H

typedef long long time64_t;

#define mktime64(t) ((time64_t) mktime(t))

#endif
