#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

typedef struct {
    void **slot;
    const char *name;
    int module;
    void *missing;
} Binding;

extern const Binding compat_gles_table[];
extern const int compat_gles_count;

typedef void *(__stdcall *GetCurrent)(void);
typedef unsigned int (__stdcall *QueryContext)(void *, void *, int, int *);

static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static HMODULE modules[3];

static BOOL CALLBACK bind_all(PINIT_ONCE control, PVOID parameter, PVOID *context)
{
    int i;
    (void) control;
    (void) parameter;
    (void) context;
    modules[0] = LoadLibraryA("libEGL_translator.dll");
    modules[1] = LoadLibraryA("libGLES_CM_translator.dll");
    modules[2] = LoadLibraryA("libGLES_V2_translator.dll");
    for (i = 0; i < compat_gles_count; i++) {
        const Binding *binding = &compat_gles_table[i];
        HMODULE module = modules[binding->module];
        void *call = module ? (void *) GetProcAddress(module, binding->name) : NULL;
        size_t length = strlen(binding->name);
        char core[64];
        if (!call && module && length > 3 && length < sizeof(core) && !strcmp(binding->name + length - 3, "OES")) {
            memcpy(core, binding->name, length - 3);
            core[length - 3] = 0;
            call = (void *) GetProcAddress(module, core);
        }
        *binding->slot = call ? call : binding->missing;
    }
    return TRUE;
}

void compat_gles_load(void)
{
    InitOnceExecuteOnce(&once, bind_all, NULL, NULL);
}

int compat_gles_version(void)
{
    GetCurrent context_call, display_call;
    QueryContext query;
    void *context;
    int version = 1;
    compat_gles_load();
    if (!modules[0])
        return 1;
    context_call = (GetCurrent) GetProcAddress(modules[0], "eglGetCurrentContext");
    display_call = (GetCurrent) GetProcAddress(modules[0], "eglGetCurrentDisplay");
    query = (QueryContext) GetProcAddress(modules[0], "eglQueryContext");
    context = context_call ? context_call() : NULL;
    if (context && display_call && query)
        query(display_call(), context, 0x3098, &version);
    return version;
}
