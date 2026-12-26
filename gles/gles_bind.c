#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <string.h>

typedef struct {
    void **slot;
    const char *name;
    int module;
    void *missing;
} Binding;

extern const Binding compat_gles_table[];
extern const int compat_gles_count;

typedef void *(*GetCurrent)(void);
typedef unsigned int (*QueryContext)(void *, void *, int, int *);

static pthread_once_t once = PTHREAD_ONCE_INIT;
static void *modules[3];

static void bind_all(void)
{
    int i;
    modules[0] = dlopen("libEGL_translator.so", RTLD_LAZY | RTLD_LOCAL);
    modules[1] = dlopen("libGLES_CM_translator.so", RTLD_LAZY | RTLD_LOCAL);
    modules[2] = dlopen("libGLES_V2_translator.so", RTLD_LAZY | RTLD_LOCAL);
    for (i = 0; i < compat_gles_count; i++) {
        const Binding *binding = &compat_gles_table[i];
        void *module = modules[binding->module];
        void *call = module ? dlsym(module, binding->name) : NULL;
        size_t length = strlen(binding->name);
        char core[64];
        if (!call && module && length > 3 && length < sizeof(core) && !strcmp(binding->name + length - 3, "OES")) {
            memcpy(core, binding->name, length - 3);
            core[length - 3] = 0;
            call = dlsym(module, core);
        }
        *binding->slot = call ? call : binding->missing;
    }
}

void compat_gles_load(void)
{
    pthread_once(&once, bind_all);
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
    context_call = (GetCurrent) dlsym(modules[0], "eglGetCurrentContext");
    display_call = (GetCurrent) dlsym(modules[0], "eglGetCurrentDisplay");
    query = (QueryContext) dlsym(modules[0], "eglQueryContext");
    context = context_call ? context_call() : NULL;
    if (context && display_call && query)
        query(display_call(), context, 0x3098, &version);
    return version;
}
