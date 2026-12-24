#ifndef COMPAT_ICU_MAP_H
#define COMPAT_ICU_MAP_H

#include <windows.h>

const char *compat_translate_path(const char *file_path, char *buf, size_t span);

static inline HANDLE compat_icu_open_file(const char *file_path, DWORD accessMode, DWORD shareMode, LPSECURITY_ATTRIBUTES secAttrs,
                                       DWORD disp, DWORD flagSet, HANDLE tmplHandle)
{
    char buf[1024];
    return CreateFileA(compat_translate_path(file_path, buf, sizeof(buf)), accessMode, shareMode, secAttrs, disp, flagSet, tmplHandle);
}

#define CreateFileA compat_icu_open_file

#endif
