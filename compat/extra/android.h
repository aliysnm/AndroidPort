#ifndef COMPAT_EXT_ANDROID_H
#define COMPAT_EXT_ANDROID_H

#include "../include/compat.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <log/uio.h>

#define OS_PATH_SEPARATOR '/'
#define HAVE_STRLCPY 1

typedef long suseconds_t;

#ifdef __cplusplus
extern "C" {
#endif
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
#ifdef __cplusplus
}
#endif

static inline long random(void)
{
    return rand();
}

#ifndef BYTE_ORDER
#define LITTLE_ENDIAN 1234
#define BIG_ENDIAN 4321
#define BYTE_ORDER LITTLE_ENDIAN
#endif

static inline int getpagesize(void)
{
    return 4096;
}

static inline size_t strlcpy(char *dest, const char *srcRef, size_t span)
{
    size_t dataLen = strlen(srcRef);
    if (span) {
        size_t copyBuf = dataLen < span - 1 ? dataLen : span - 1;
        memcpy(dest, srcRef, copyBuf);
        dest[copyBuf] = 0;
    }
    return dataLen;
}

#endif
