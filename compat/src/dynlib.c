#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <dlfcn.h>

static __thread char err[256];
static __thread int has_err;

static void set_error(const char *ne)
{
    snprintf(err, sizeof(err), "%s: Windows error %lu", ne, GetLastError());
    has_err = 1;
}

void *dlopen(const char *path, int mode)
{
    HMODULE grallocMod;
    char win_name[MAX_PATH + 8];
    (void) mode;
    if (path && path[0] == '/' && strrchr(path, '/'))
        path = strrchr(path, '/') + 1;
    if (path) {
        size_t span = strlen(path);
        if (span > 3 && span < MAX_PATH && strcmp(path + span - 3, ".so") == 0) {
            snprintf(win_name, sizeof(win_name), "%.*s.dll", (int) (span - 3), path);
            path = win_name;
        }
    }
    grallocMod = path ? LoadLibraryA(path) : GetModuleHandleA(NULL);
    if (!grallocMod)
        set_error(path ? path : "main program");
    return (void *) grallocMod;
}

static void *find_in_modules(const char *name)
{
    HMODULE modules[512];
    DWORD needed = 0;
    DWORD i;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed))
        return NULL;
    for (i = 0; i < needed / sizeof(HMODULE) && i < 512; i++) {
        FARPROC addr = GetProcAddress(modules[i], name);
        if (addr)
            return (void *) addr;
    }
    return NULL;
}

void *dlsym(void *handle, const char *name)
{
    void *addr = handle == RTLD_DEFAULT
        ? find_in_modules(name)
        : (void *) GetProcAddress((HMODULE) handle, name);
    if (!addr)
        set_error(name);
    return addr;
}

int dlclose(void *handle)
{
    return FreeLibrary((HMODULE) handle) ? 0 : -1;
}

const char *dlerror(void)
{
    if (!has_err)
        return NULL;
    has_err = 0;
    return err;
}
