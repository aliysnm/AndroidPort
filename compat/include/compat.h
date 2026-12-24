#ifndef COMPAT_H
#define COMPAT_H

#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

typedef unsigned int uid_t;
typedef unsigned int gid_t;

#ifdef __cplusplus
#include <cmath>
#endif

static inline int ffs(int value)
{
    return __builtin_ffs(value);
}

#define isnanf(value) __builtin_isnan(value)

#define OS_SHARED_LIB_FORMAT_STR "lib%s.dll"

#ifndef TEMP_FAILURE_RETRY
#define TEMP_FAILURE_RETRY(expression) \
    ({ \
        __typeof__(expression) retVal_; \
        do { \
            retVal_ = (expression); \
        } while (retVal_ == -1 && errno == EINTR); \
        retVal_; \
    })
#endif

#include <errno.h>
#include <string.h>
#include <sys/select.h>

static inline int strerror_r(int number, char *buffer, size_t length)
{
    return strerror_s(buffer, length, number);
}

#endif
