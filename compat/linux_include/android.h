#ifndef COMPAT_EXT_ANDROID_H
#define COMPAT_EXT_ANDROID_H

#include "compat.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <sys/uio.h>

#ifndef OS_PATH_SEPARATOR
#define OS_PATH_SEPARATOR '/'
#endif

#ifndef BYTE_ORDER
#define LITTLE_ENDIAN 1234
#define BIG_ENDIAN 4321
#define BYTE_ORDER LITTLE_ENDIAN
#endif

#if !defined(__GLIBC__) || (__GLIBC__ < 2) || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 38)
#ifndef HAVE_STRLCPY
#define HAVE_STRLCPY 1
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
#endif

#endif
