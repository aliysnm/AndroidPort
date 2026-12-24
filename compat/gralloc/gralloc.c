#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cutils/ashmem.h>
#include <cutils/native_handle.h>
#include <hardware/gralloc.h>
#include <hardware/power.h>
#include <system/graphics.h>

#define GRALLOC_MAGIC 0x55594d47

typedef struct BufferNode {
    native_handle_t baseHandle;
    int fd;
    int magic;
    int widthPx;
    int heightPx;
    int step;
    int fmt;
    int allocSize;
    int addr;
} BufferNode;

#define HANDLE_INT_COUNT 7

static BufferNode *get_buf(buffer_handle_t handle)
{
    BufferNode *t = (BufferNode *) handle;
    if (!t || t->baseHandle.numFds != 1 || t->baseHandle.numInts != HANDLE_INT_COUNT || t->magic != GRALLOC_MAGIC)
        return NULL;
    return t;
}

static int map_buf(BufferNode *t)
{
    void *addr = mmap(NULL, t->allocSize, PROT_READ | PROT_WRITE, MAP_SHARED, t->fd, 0);
    if (addr == MAP_FAILED)
        return -errno;
    t->addr = (int) addr;
    return 0;
}

static int registerSession(struct gralloc_module_t const *module, buffer_handle_t handle)
{
    BufferNode *t = get_buf(handle);
    (void) module;
    return t ? map_buf(t) : -EINVAL;
}

static int unregister_buf(struct gralloc_module_t const *module, buffer_handle_t handle)
{
    BufferNode *t = get_buf(handle);
    (void) module;
    if (!t)
        return -EINVAL;
    if (t->addr)
        munmap((void *) t->addr, t->allocSize);
    t->addr = 0;
    return 0;
}

static int lock_buf(struct gralloc_module_t const *module, buffer_handle_t handle, int usage,
                   int l, int topEdge, int w, int h, void **vaddr)
{
    BufferNode *t = get_buf(handle);
    (void) module;
    (void) usage;
    (void) l;
    (void) topEdge;
    (void) w;
    (void) h;
    if (!t || !t->addr)
        return -EINVAL;
    *vaddr = (void *) t->addr;
    return 0;
}

static int unlock_buf(struct gralloc_module_t const *module, buffer_handle_t handle)
{
    (void) module;
    return get_buf(handle) ? 0 : -EINVAL;
}

static int pixel_bytes(int fmt)
{
    switch (fmt) {
    case HAL_PIXEL_FORMAT_RGBA_8888:
    case HAL_PIXEL_FORMAT_RGBX_8888:
    case HAL_PIXEL_FORMAT_BGRA_8888:
        return 4;
    case HAL_PIXEL_FORMAT_RGB_888:
        return 3;
    case HAL_PIXEL_FORMAT_RGB_565:
    case 6:
    case 7:
        return 2;
    case HAL_PIXEL_FORMAT_BLOB:
        return 1;
    default:
        return 0;
    }
}

static int alloc_buf(struct alloc_device_t *dev, int w, int h, int format, int usage,
                buffer_handle_t *handle, int *stride)
{
    int bpp = pixel_bytes(format);
    int step = (w + 15) & ~15;
    BufferNode *t;
    (void) dev;
    (void) usage;
    if (w <= 0 || h <= 0 || !bpp)
        return -EINVAL;
    if (format == HAL_PIXEL_FORMAT_BLOB)
        step = w;
    t = (BufferNode *) native_handle_create(1, HANDLE_INT_COUNT);
    if (!t)
        return -ENOMEM;
    t->magic = GRALLOC_MAGIC;
    t->widthPx = w;
    t->heightPx = h;
    t->step = step;
    t->fmt = format;
    t->allocSize = (step * h * bpp + 4095) & ~4095;
    t->addr = 0;
    t->fd = ashmem_create_region("gralloc", t->allocSize);
    if (t->fd < 0 || map_buf(t) != 0) {
        if (t->fd >= 0)
            close(t->fd);
        native_handle_delete(&t->baseHandle);
        return -ENOMEM;
    }
    *handle = &t->baseHandle;
    *stride = step;
    return 0;
}

static int free_buf(struct alloc_device_t *dev, buffer_handle_t handle)
{
    BufferNode *t = get_buf(handle);
    (void) dev;
    if (!t)
        return -EINVAL;
    if (t->addr)
        munmap((void *) t->addr, t->allocSize);
    close(t->fd);
    native_handle_delete(&t->baseHandle);
    return 0;
}

static int device_close(struct hw_device_t *device)
{
    (void) device;
    return 0;
}

static int device_open(const struct hw_module_t *module, const char *id, struct hw_device_t **device);

static struct hw_module_methods_t methods = { device_open };

static gralloc_module_t grallocMod = {
    {
        HARDWARE_MODULE_TAG, GRALLOC_MODULE_API_VERSION_0_1, HARDWARE_HAL_API_VERSION,
        GRALLOC_HARDWARE_MODULE_ID, "compat gralloc", "AndroidPort", &methods, NULL, {0}
    },
    registerSession, unregister_buf, lock_buf, unlock_buf, NULL, NULL, {0}
};

static alloc_device_t hwDev;

static int device_open(const struct hw_module_t *module, const char *id, struct hw_device_t **device)
{
    if (strcmp(id, GRALLOC_HARDWARE_GPU0))
        return -ENOENT;
    hwDev.common.tag = HARDWARE_DEVICE_TAG;
    hwDev.common.version = GRALLOC_DEVICE_API_VERSION_0_1;
    hwDev.common.module = (struct hw_module_t *) module;
    hwDev.common.close = device_close;
    hwDev.alloc = alloc_buf;
    hwDev.free = free_buf;
    *device = &hwDev.common;
    return 0;
}

static void power_init(struct power_module *m)
{
    (void) m;
}

static void power_interactive(struct power_module *m, int isOpen)
{
    (void) m;
    (void) isOpen;
}

static void power_hint(struct power_module *m, power_hint_t hint, void *payload)
{
    (void) m;
    (void) hint;
    (void) payload;
}

static struct power_module power_module_inst = {
    .common = { .tag = HARDWARE_MODULE_TAG, .id = POWER_HARDWARE_MODULE_ID, .name = "compat power" },
    .init = power_init,
    .setInteractive = power_interactive,
    .powerHint = power_hint
};

int hw_get_module(const char *id, const struct hw_module_t **module)
{
    if (!strcmp(id, POWER_HARDWARE_MODULE_ID)) {
        *module = &power_module_inst.common;
        return 0;
    }
    if (strcmp(id, GRALLOC_HARDWARE_MODULE_ID)) {
        *module = NULL;
        return -ENOENT;
    }
    *module = &grallocMod.common;
    return 0;
}

int hw_get_module_by_class(const char *class_id, const char *inst, const struct hw_module_t **module)
{
    (void) inst;
    return hw_get_module(class_id, module);
}
