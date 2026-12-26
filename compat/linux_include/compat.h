#ifndef COMPAT_H
#define COMPAT_H

#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
#include <sys/resource.h>
#include <errno.h>
#include <string.h>
#include <math.h>

#ifdef __cplusplus
#include <cmath>
#endif

#ifndef OS_SHARED_LIB_FORMAT_STR
#define OS_SHARED_LIB_FORMAT_STR "lib%s.so"
#endif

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

#ifndef PR_SET_VMA
#define PR_SET_VMA 0x53564d41
#define PR_SET_VMA_ANON_NAME 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

const char *compat_translate_path(const char *path, char *out, size_t size);
const char *compat_runtime_dir(char *out, size_t size);
int compat_power_signal(const char *kind);

#ifdef __cplusplus
}
#endif

#endif
