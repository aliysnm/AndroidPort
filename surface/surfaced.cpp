#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <utils/Errors.h>
#include <utils/Timers.h>
#include <utils/SortedVector.h>
#include <utils/String8.h>
#include <utils/Vector.h>
#include <binder/IPCThreadState.h>
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <binder/ProcessState.h>
#include <gui/BitTube.h>
#include <gui/BufferQueue.h>
#include <gui/CpuConsumer.h>
#include <gui/DisplayEventReceiver.h>
#include <gui/GraphicBufferAlloc.h>
#include <gui/IDisplayEventConnection.h>
#include <gui/ISurfaceComposer.h>
#include <gui/ISurfaceComposerClient.h>
#include <ui/DisplayInfo.h>
#include <ui/PixelFormat.h>
#include <private/gui/LayerState.h>
#include <system/graphics.h>

#include "boot_animation.h"
#include "boot_logo.h"
#include "gpu.h"
#include "window_thread.h"

using namespace android;

static int SCREEN_W = 1280;
static int SCREEN_H = 800;
static int SCREEN_DPI = 160;
static int PHYS_W = 1280;
static int PHYS_H = 800;
static int desired_orientation = 0;
static int desired_width = 0;
static int desired_height = 0;
static Rect desired_frame;
static volatile bool boot_finished;
static const uint32_t SET_FORCED_DISPLAY_SIZE = 8;
static pthread_mutex_t size_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t size_changed = PTHREAD_COND_INITIALIZER;
static bool size_pending;

static pthread_mutex_t lockObj = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wasChanged = PTHREAD_COND_INITIALIZER;
static bool dirty = true;

static void mark_dirty()
{
    pthread_mutex_lock(&lockObj);
    dirty = true;
    pthread_cond_signal(&wasChanged);
    pthread_mutex_unlock(&lockObj);
}

static void request_size()
{
    pthread_mutex_lock(&size_mutex);
    size_pending = true;
    pthread_cond_signal(&size_changed);
    pthread_mutex_unlock(&size_mutex);
}

static void* size_thread(void*)
{
    for (;;) {
        pthread_mutex_lock(&size_mutex);
        while (!size_pending)
            pthread_cond_wait(&size_changed, &size_mutex);
        size_pending = false;
        pthread_mutex_unlock(&size_mutex);
        if (!boot_finished)
            continue;
        int width = 0, height = 0;
        yp_client_size(&width, &height);
        if (width <= 0 || height <= 0)
            continue;
        sp<IBinder> manager = defaultServiceManager()->checkService(String16("window"));
        if (manager == NULL)
            continue;
        Parcel data, reply;
        data.writeInterfaceToken(String16("android.view.IWindowManager"));
        data.writeInt32(0);
        data.writeInt32(width);
        data.writeInt32(height);
        manager->transact(SET_FORCED_DISPLAY_SIZE, data, &reply);
    }
    return NULL;
}

class SurfaceLayer : public CpuConsumer::FrameAvailableListener {
public:
    String8 itemName;
    sp<IBinder> layerHandle;
    sp<BufferQueue> queue;
    sp<CpuConsumer> consumer;
    CpuConsumer::LockedBuffer frontBuf;
    bool filled;
    bool is_dim;
    bool isOpaque;
    bool isVisible;
    bool has_new_frame;
    bool texture_stale;
    float x, y, opacityLevel;
    float dsdx, dtdy;
    uint32_t z, w, h, orderIndex;
    Rect cropRect;
    const void* owner;

    virtual void onFrameAvailable()
    {
        pthread_mutex_lock(&lockObj);
        has_new_frame = true;
        dirty = true;
        pthread_cond_signal(&wasChanged);
        pthread_mutex_unlock(&lockObj);
    }

    void acquire_frame()
    {
        if (consumer == NULL || !has_new_frame)
            return;
        has_new_frame = false;
        for (;;) {
            CpuConsumer::LockedBuffer newVal;
            memset(&newVal, 0, sizeof(newVal));
            if (consumer->lockNextBuffer(&newVal) != NO_ERROR)
                break;
            if (filled)
                consumer->unlockBuffer(frontBuf);
            frontBuf = newVal;
            filled = true;
            texture_stale = true;
        }
    }
};

static Vector< sp<SurfaceLayer> > layers;
static uint32_t layer_seq;
static Vector<uint32_t> forgotten_layers;
static bool gpu_active;

static uint32_t blend_pixel(uint32_t alt, uint32_t upper, uint32_t ratioValue)
{
    uint32_t r = upper & 0xff, g = (upper >> 8) & 0xff, b = (upper >> 16) & 0xff, a = upper >> 24;
    if (ratioValue < 255) {
        r = r * ratioValue / 255;
        g = g * ratioValue / 255;
        b = b * ratioValue / 255;
        a = a * ratioValue / 255;
    }
    uint32_t invAlpha = 255 - a;
    r += (alt & 0xff) * invAlpha / 255;
    g += ((alt >> 8) & 0xff) * invAlpha / 255;
    b += ((alt >> 16) & 0xff) * invAlpha / 255;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return 0xff000000u | (b << 16) | (g << 8) | r;
}

static uint32_t sample_pixel(const CpuConsumer::LockedBuffer& t, int x, int y)
{
    if (t.format == HAL_PIXEL_FORMAT_RGB_565) {
        uint16_t p = ((const uint16_t*) t.data)[y * t.stride + x];
        uint32_t r = (p >> 11) << 3, g = ((p >> 5) & 0x3f) << 2, b = (p & 0x1f) << 3;
        return 0xff000000u | (b << 16) | (g << 8) | r;
    }
    if (t.format == HAL_PIXEL_FORMAT_RGB_888) {
        const uint8_t* p = t.data + (y * t.stride + x) * 3;
        return 0xff000000u | (p[2] << 16) | (p[1] << 8) | p[0];
    }
    uint32_t p = ((const uint32_t*) t.data)[y * t.stride + x];
    if (t.format == HAL_PIXEL_FORMAT_RGBX_8888)
        return p | 0xff000000u;
    if (t.format == HAL_PIXEL_FORMAT_BGRA_8888)
        return (p & 0xff00ff00u) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
    return p;
}

static bool covers_screen(const SurfaceLayer* k)
{
    if (!k->isVisible || k->is_dim || !k->filled || !k->isOpaque || k->opacityLevel < 1)
        return false;
    const CpuConsumer::LockedBuffer& t = k->frontBuf;
    float sx = k->dsdx > 0 ? k->dsdx : 1, sy = k->dtdy > 0 ? k->dtdy : 1;
    if (k->cropRect.isValid() && !k->cropRect.isEmpty())
        return false;
    return k->x <= 0 && k->y <= 0 && k->x + t.width * sx >= SCREEN_W && k->y + t.height * sy >= SCREEN_H;
}

static void draw_layer(uint32_t* dest, SurfaceLayer* k)
{
    uint32_t ratioValue = k->opacityLevel >= 1 ? 255 : (k->opacityLevel <= 0 ? 0 : (uint32_t) (k->opacityLevel * 255 + 0.5f));
    if (!k->isVisible || !ratioValue)
        return;
    if (k->is_dim) {
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
            dest[i] = blend_pixel(dest[i], 0xff000000u, ratioValue);
        return;
    }
    if (!k->filled)
        return;
    const CpuConsumer::LockedBuffer& t = k->frontBuf;
    float sx = k->dsdx > 0 ? k->dsdx : 1, sy = k->dtdy > 0 ? k->dtdy : 1;
    int leftSide = 0, upper = 0, rightSide = t.width, alt = t.height;
    if (k->cropRect.isValid() && !k->cropRect.isEmpty()) {
        if (k->cropRect.left > leftSide) leftSide = k->cropRect.left;
        if (k->cropRect.top > upper) upper = k->cropRect.top;
        if (k->cropRect.right < rightSide) rightSide = k->cropRect.right;
        if (k->cropRect.bottom < alt) alt = k->cropRect.bottom;
    }
    int kx = (int) k->x, ky = (int) k->y;
    int x0 = kx + (int) (leftSide * sx), x1 = kx + (int) (rightSide * sx);
    int y0 = ky + (int) (upper * sy), y1 = ky + (int) (alt * sy);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SCREEN_W) x1 = SCREEN_W;
    if (y1 > SCREEN_H) y1 = SCREEN_H;
    bool scaled = sx != 1 || sy != 1;
    for (int y = y0; y < y1; y++) {
        int by = scaled ? (int) ((y - ky) / sy) : y - ky;
        if (by < 0 || by >= (int) t.height)
            continue;
        uint32_t* line = dest + y * SCREEN_W;
        if (!scaled && ratioValue == 255 && (t.format == HAL_PIXEL_FORMAT_RGBA_8888 || t.format == HAL_PIXEL_FORMAT_RGBX_8888)) {
            int upper_bound = x1 < kx + (int) t.width ? x1 : kx + (int) t.width;
            const uint32_t* srcRef = (const uint32_t*) t.data + by * t.stride - kx;
            uint32_t extra = (k->isOpaque || t.format == HAL_PIXEL_FORMAT_RGBX_8888) ? 0xff000000u : 0;
            for (int x = x0 > kx ? x0 : kx; x < upper_bound; x++) {
                uint32_t p = srcRef[x] | extra;
                if (p >= 0xff000000u)
                    line[x] = p;
                else if (p)
                    line[x] = blend_pixel(line[x], p, 255);
            }
            continue;
        }
        for (int x = x0; x < x1; x++) {
            int bx = scaled ? (int) ((x - kx) / sx) : x - kx;
            if (bx < 0 || bx >= (int) t.width)
                continue;
            uint32_t p = sample_pixel(t, bx, by);
            if (k->isOpaque)
                p |= 0xff000000u;
            if (ratioValue == 255 && (p >> 24) == 255)
                line[x] = p;
            else
                line[x] = blend_pixel(line[x], p, ratioValue);
        }
    }
}

static int gpu_format(uint32_t format)
{
    switch (format) {
    case HAL_PIXEL_FORMAT_RGBA_8888: return GPU_FORMAT_RGBA;
    case HAL_PIXEL_FORMAT_RGBX_8888: return GPU_FORMAT_RGBX;
    case HAL_PIXEL_FORMAT_BGRA_8888: return GPU_FORMAT_BGRA;
    case HAL_PIXEL_FORMAT_RGB_888: return GPU_FORMAT_RGB888;
    case HAL_PIXEL_FORMAT_RGB_565: return GPU_FORMAT_RGB565;
    default: return 0;
    }
}

static void draw_on_gpu(SurfaceLayer* k)
{
    float alpha = k->opacityLevel >= 1 ? 1.0f : (k->opacityLevel <= 0 ? 0.0f : k->opacityLevel);
    if (!k->isVisible || alpha <= 0)
        return;
    if (k->is_dim) {
        gpu_dim(alpha);
        return;
    }
    if (!k->filled || !gpu_format(k->frontBuf.format))
        return;
    const CpuConsumer::LockedBuffer& t = k->frontBuf;
    float sx = k->dsdx > 0 ? k->dsdx : 1, sy = k->dtdy > 0 ? k->dtdy : 1;
    int leftSide = 0, upper = 0, rightSide = t.width, alt = t.height;
    if (k->cropRect.isValid() && !k->cropRect.isEmpty()) {
        if (k->cropRect.left > leftSide) leftSide = k->cropRect.left;
        if (k->cropRect.top > upper) upper = k->cropRect.top;
        if (k->cropRect.right < rightSide) rightSide = k->cropRect.right;
        if (k->cropRect.bottom < alt) alt = k->cropRect.bottom;
    }
    if (rightSide <= leftSide || alt <= upper)
        return;
    int kx = (int) k->x, ky = (int) k->y;
    GpuLayer layer;
    layer.layer = k->orderIndex;
    layer.pixels = t.data;
    layer.width = t.width;
    layer.height = t.height;
    layer.stride = t.stride;
    layer.format = gpu_format(t.format);
    layer.changed = k->texture_stale;
    layer.left = kx + leftSide * sx;
    layer.top = ky + upper * sy;
    layer.right = kx + rightSide * sx;
    layer.bottom = ky + alt * sy;
    layer.u0 = (float) leftSide / t.width;
    layer.v0 = (float) upper / t.height;
    layer.u1 = (float) rightSide / t.width;
    layer.v1 = (float) alt / t.height;
    layer.alpha = alpha;
    layer.opaque = k->isOpaque || layer.format == GPU_FORMAT_RGBX || layer.format == GPU_FORMAT_RGB565 || layer.format == GPU_FORMAT_RGB888;
    k->texture_stale = false;
    gpu_draw(&layer);
}

static int compare_layers(const sp<SurfaceLayer>* a, const sp<SurfaceLayer>* b)
{
    if ((*a)->z != (*b)->z)
        return (*a)->z < (*b)->z ? -1 : 1;
    return (*a)->orderIndex < (*b)->orderIndex ? -1 : ((*a)->orderIndex > (*b)->orderIndex ? 1 : 0);
}

static void wait_next_frame(nsecs_t* deadline);

static volatile bool snapshot_pending;
static volatile bool snapshot_due;

static void* snapshot_writer(void* path)
{
    for (;;) {
        usleep(500000);
        if (snapshot_pending) {
            snapshot_pending = false;
            if (gpu_active) {
                snapshot_due = true;
                mark_dirty();
            } else {
                swin_save((const char*) path);
            }
        }
    }
    return NULL;
}

static void consume_frames()
{
    pthread_mutex_lock(&lockObj);
    Vector< sp<SurfaceLayer> > current(layers);
    Vector<uint32_t> forgotten(forgotten_layers);
    forgotten_layers.clear();
    pthread_mutex_unlock(&lockObj);
    for (size_t i = 0; gpu_active && i < forgotten.size(); i++)
        gpu_forget(forgotten[i]);
    for (size_t i = 0; i < current.size(); i++)
        current[i]->acquire_frame();
}

static void blit_boot_layer(uint32_t* dest, int width, int height, const GpuLayer& part)
{
    int left = (int) part.left, top = (int) part.top;
    float span_x = part.right - part.left, span_y = part.bottom - part.top;
    const uint32_t* pixels = (const uint32_t*) part.pixels;
    if (span_x <= 0 || span_y <= 0 || part.width <= 0 || part.height <= 0)
        return;
    for (int y = top < 0 ? 0 : top; y < (int) part.bottom && y < height; y++) {
        int row = (int) ((part.v0 + (y + 0.5f - part.top) / span_y * (part.v1 - part.v0)) * part.height);
        row = row < 0 ? 0 : row >= part.height ? part.height - 1 : row;
        for (int x = left < 0 ? 0 : left; x < (int) part.right && x < width; x++) {
            int column = (int) ((part.u0 + (x + 0.5f - part.left) / span_x * (part.u1 - part.u0)) * part.width);
            column = column < 0 ? 0 : column >= part.width ? part.width - 1 : column;
            uint32_t p = pixels[row * part.stride + column];
            uint32_t swapped = (p & 0xff00ff00u) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
            dest[y * width + x] = blend_pixel(dest[y * width + x], swapped, 255);
        }
    }
}

static void draw_boot_frame(double seconds, const char* snapshot_path)
{
    int width = 0, height = 0;
    yp_client_size(&width, &height);
    if (width <= 0 || height <= 0)
        return;
    GpuLayer parts[BOOT_LOGO_LAYERS];
    int count = boot_logo_frame(width, height, seconds, parts);
    if (gpu_active) {
        if (!gpu_begin(width, height, width, height))
            return;
        for (int i = 0; i < count; i++)
            gpu_draw(&parts[i]);
        const char* target = snapshot_due ? snapshot_path : NULL;
        snapshot_due = false;
        gpu_end(target);
        if (!target)
            snapshot_pending = true;
        return;
    }
    Vector<uint32_t> canvas;
    canvas.insertAt(0xff000000u, 0, width * height);
    for (int i = 0; i < count; i++)
        blit_boot_layer(canvas.editArray(), width, height, parts[i]);
    swin_show(canvas.array(), width, height);
    snapshot_pending = true;
}

static void play_boot_logo(const char* snapshot_path)
{
    const nsecs_t frame_period = (nsecs_t) (1e9 / boot_logo_fps());
    nsecs_t start = systemTime(SYSTEM_TIME_MONOTONIC);
    nsecs_t next_frame = start;
    while (!boot_finished || (boot_logo_busy((systemTime(SYSTEM_TIME_MONOTONIC) - start) / 1e9)
                              && systemTime(SYSTEM_TIME_MONOTONIC) - start < 60000000000LL)) {
        consume_frames();
        nsecs_t now = systemTime(SYSTEM_TIME_MONOTONIC);
        if (now >= next_frame) {
            draw_boot_frame((now - start) / 1e9, snapshot_path);
            next_frame = now + frame_period;
        }
        usleep(4000);
    }
    if (gpu_active) {
        gpu_forget(BOOT_ANIMATION_BACKGROUND);
        gpu_forget(BOOT_ANIMATION_FRAME);
        gpu_forget(BOOT_LOGO_SHINE);
        gpu_forget(BOOT_LOGO_MASK);
    }
}

static void* compositor_thread(void*)
{
    uint32_t* dest = NULL;
    size_t capacity = 0;
    nsecs_t deadline = 0;
    const char* snapshot_path = getenv("SURFACE_FRAME");
    if (!getenv("COMPAT_NO_GPU") && yp_window() && gpu_start(yp_window())) {
        gpu_active = true;
        yp_set_redraw(mark_dirty);
    }
    if (boot_logo_load(getenv("COMPAT_ROOT")))
        play_boot_logo(snapshot_path);
    for (;;) {
        pthread_mutex_lock(&lockObj);
        while (!dirty)
            pthread_cond_wait(&wasChanged, &lockObj);
        dirty = false;
        int direction = desired_orientation;
        SCREEN_W = desired_width;
        SCREEN_H = desired_height;
        Rect frame = desired_frame;
        if (SCREEN_W <= 0 || SCREEN_H <= 0) {
            SCREEN_W = (direction & 1) ? PHYS_H : PHYS_W;
            SCREEN_H = (direction & 1) ? PHYS_W : PHYS_H;
            frame = Rect(SCREEN_W, SCREEN_H);
        }
        Vector< sp<SurfaceLayer> > sorted_layers(layers);
        Vector<uint32_t> forgotten(forgotten_layers);
        forgotten_layers.clear();
        pthread_mutex_unlock(&lockObj);
        for (size_t i = 0; gpu_active && i < forgotten.size(); i++)
            gpu_forget(forgotten[i]);
        yp_set_screen(SCREEN_W, SCREEN_H, direction, frame.left, frame.top, frame.right, frame.bottom);

        sorted_layers.sort(compare_layers);
        size_t first = 0;
        for (size_t i = 0; i < sorted_layers.size(); i++) {
            sorted_layers[i]->acquire_frame();
            if (covers_screen(sorted_layers[i].get()))
                first = i;
        }
        if (gpu_active) {
            int width, height;
            yp_client_size(&width, &height);
            if (gpu_begin(SCREEN_W, SCREEN_H, width, height)) {
                for (size_t i = first; i < sorted_layers.size(); i++)
                    draw_on_gpu(sorted_layers[i].get());
                const char* target = snapshot_due ? snapshot_path : NULL;
                snapshot_due = false;
                gpu_end(target);
                if (!target)
                    snapshot_pending = true;
            }
        } else {
            size_t needed = (size_t) SCREEN_W * SCREEN_H;
            if (needed > capacity) {
                free(dest);
                dest = (uint32_t*) malloc(needed * 4);
                capacity = dest ? needed : 0;
            }
            if (dest) {
                if (sorted_layers.isEmpty() || !covers_screen(sorted_layers[first].get()))
                    for (size_t i = 0; i < needed; i++)
                        dest[i] = 0xff000000u;
                for (size_t i = first; i < sorted_layers.size(); i++)
                    draw_layer(dest, sorted_layers[i].get());
                swin_show(dest, SCREEN_W, SCREEN_H);
                snapshot_pending = true;
            }
        }
        wait_next_frame(&deadline);
    }
    return NULL;
}

static void remove_layer(const void* owner, const sp<IBinder>& layerHandle)
{
    Vector< sp<SurfaceLayer> > removed;
    pthread_mutex_lock(&lockObj);
    for (size_t i = 0; i < layers.size();) {
        if ((owner && layers[i]->owner == owner) || (layerHandle != NULL && layers[i]->layerHandle == layerHandle)) {
            removed.add(layers[i]);
            forgotten_layers.add(layers[i]->orderIndex);
            layers.removeAt(i);
        } else {
            i++;
        }
    }
    dirty = true;
    pthread_cond_signal(&wasChanged);
    pthread_mutex_unlock(&lockObj);
}

class SurfaceClient : public BnSurfaceComposerClient {
public:
    virtual ~SurfaceClient() { remove_layer(this, NULL); }

    virtual status_t createSurface(const String8& name, uint32_t w, uint32_t h, PixelFormat format, uint32_t flags,
                                   sp<IBinder>* handle, sp<IGraphicBufferProducer>* gbp)
    {
        sp<SurfaceLayer> k = new SurfaceLayer();
        k->itemName = name;
        k->layerHandle = new BBinder();
        k->filled = false;
        k->has_new_frame = false;
        k->texture_stale = false;
        k->is_dim = (flags & ISurfaceComposerClient::eFXSurfaceMask) == ISurfaceComposerClient::eFXSurfaceDim;
        k->isOpaque = (flags & ISurfaceComposerClient::eOpaque) != 0;
        k->isVisible = !(flags & ISurfaceComposerClient::eHidden);
        k->x = k->y = 0;
        k->z = 0;
        k->w = w;
        k->h = h;
        k->opacityLevel = 1;
        k->dsdx = k->dtdy = 1;
        k->cropRect.makeInvalid();
        k->owner = this;
        memset(&k->frontBuf, 0, sizeof(k->frontBuf));
        if (!k->is_dim) {
            k->queue = new BufferQueue(new GraphicBufferAlloc());
            k->consumer = new CpuConsumer(k->queue, 2, true);
            k->consumer->setName(name);
            if (w && h)
                k->consumer->setDefaultBufferSize(w, h);
            if (format == PIXEL_FORMAT_TRANSPARENT || format == PIXEL_FORMAT_TRANSLUCENT || format <= 0)
                format = PIXEL_FORMAT_RGBA_8888;
            else if (format == PIXEL_FORMAT_OPAQUE)
                format = PIXEL_FORMAT_RGBX_8888;
            k->consumer->setDefaultBufferFormat(format);
            k->consumer->setFrameAvailableListener(k);
            *gbp = k->queue;
        }
        *handle = k->layerHandle;
        pthread_mutex_lock(&lockObj);
        k->orderIndex = ++layer_seq;
        layers.add(k);
        pthread_mutex_unlock(&lockObj);
        return NO_ERROR;
    }

    virtual status_t destroySurface(const sp<IBinder>& handle)
    {
        remove_layer(NULL, handle);
        return NO_ERROR;
    }
};

class VsyncConnection : public BnDisplayEventConnection {
public:
    sp<BitTube> pipeHandle;
    int32_t ratioValue;
    uint32_t counter;
    VsyncConnection();
    virtual void onFirstRef();
    virtual sp<BitTube> getDataChannel() const { return pipeHandle; }
    virtual void setVsyncRate(uint32_t count) { ratioValue = count ? (int32_t) count : -1; }
    virtual void requestNextVsync()
    {
        if (ratioValue < 0)
            ratioValue = 0;
    }
};

static pthread_mutex_t vsync_mutex = PTHREAD_MUTEX_INITIALIZER;
static Vector< wp<VsyncConnection> > vsync_conns;

VsyncConnection::VsyncConnection() : pipeHandle(new BitTube()), ratioValue(-1), counter(0) {}

void VsyncConnection::onFirstRef()
{
    pthread_mutex_lock(&vsync_mutex);
    vsync_conns.add(this);
    pthread_mutex_unlock(&vsync_mutex);
}

static void wait_next_frame(nsecs_t* deadline)
{
    const nsecs_t period = 16666667LL;
    nsecs_t now = systemTime(SYSTEM_TIME_MONOTONIC);
    *deadline += period;
    if (*deadline <= now) {
        *deadline = now;
        return;
    }
    if (*deadline > now + period)
        *deadline = now + period;
    usleep((useconds_t) ((*deadline - now) / 1000));
}

static void* vsync_thread(void*)
{
    nsecs_t deadline = 0;
    for (;;) {
        wait_next_frame(&deadline);
        Vector< sp<VsyncConnection> > active;
        pthread_mutex_lock(&vsync_mutex);
        for (size_t i = 0; i < vsync_conns.size();) {
            sp<VsyncConnection> b = vsync_conns[i].promote();
            if (b == NULL) {
                vsync_conns.removeAt(i);
                continue;
            }
            if (b->ratioValue >= 0)
                active.add(b);
            i++;
        }
        pthread_mutex_unlock(&vsync_mutex);
        nsecs_t currentTime = systemTime(SYSTEM_TIME_MONOTONIC);
        for (size_t i = 0; i < active.size(); i++) {
            VsyncConnection* b = active[i].get();
            b->counter++;
            if (b->ratioValue > 1 && b->counter % b->ratioValue)
                continue;
            if (b->ratioValue == 0)
                b->ratioValue = -1;
            DisplayEventReceiver::Event event;
            memset(&event, 0, sizeof(event));
            event.header.type = DisplayEventReceiver::DISPLAY_EVENT_VSYNC;
            event.header.id = 0;
            event.header.timestamp = currentTime;
            event.vsync.count = b->counter;
            BitTube::sendObjects(b->pipeHandle, &event, 1);
        }
    }
    return NULL;
}

class SurfaceService : public BnSurfaceComposer {
public:
    sp<IBinder> screen;
    SurfaceService() : screen(new BBinder()) {}

    virtual sp<ISurfaceComposerClient> createConnection() { return new SurfaceClient(); }
    virtual sp<IGraphicBufferAlloc> createGraphicBufferAlloc() { return new GraphicBufferAlloc(); }
    virtual sp<IDisplayEventConnection> createDisplayEventConnection() { return new VsyncConnection(); }
    virtual sp<IBinder> createDisplay(const String8&, bool) { return new BBinder(); }
    virtual void destroyDisplay(const sp<IBinder>&) {}
    virtual sp<IBinder> getBuiltInDisplay(int32_t id)
    {
        return id == ISurfaceComposer::eDisplayIdMain ? screen : NULL;
    }

    virtual void setTransactionState(const Vector<ComposerState>& state, const Vector<DisplayState>& screens, uint32_t)
    {
        pthread_mutex_lock(&lockObj);
        for (size_t i = 0; i < screens.size(); i++) {
            const DisplayState& d = screens[i];
            if (d.token != screen || !(d.what & DisplayState::eDisplayProjectionChanged))
                continue;
            if (d.orientation < DisplayState::eOrientationUnchanged)
                desired_orientation = (int) d.orientation;
            if (d.viewport.getWidth() > 0 && d.viewport.getHeight() > 0 && d.frame.getWidth() > 0 && d.frame.getHeight() > 0) {
                desired_width = d.viewport.getWidth();
                desired_height = d.viewport.getHeight();
                desired_frame = d.frame;
            }
        }
        for (size_t i = 0; i < state.size(); i++) {
            const layer_state_t& s = state[i].state;
            for (size_t j = 0; j < layers.size(); j++) {
                SurfaceLayer* k = layers[j].get();
                if (k->layerHandle != s.surface)
                    continue;
                if (s.what & layer_state_t::ePositionChanged) {
                    k->x = s.x;
                    k->y = s.y;
                }
                if (s.what & layer_state_t::eLayerChanged)
                    k->z = s.z;
                if (s.what & layer_state_t::eSizeChanged) {
                    k->w = s.w;
                    k->h = s.h;
                    if (k->consumer != NULL && s.w && s.h)
                        k->consumer->setDefaultBufferSize(s.w, s.h);
                }
                if (s.what & layer_state_t::eAlphaChanged)
                    k->opacityLevel = s.alpha;
                if (s.what & layer_state_t::eMatrixChanged) {
                    k->dsdx = s.matrix.dsdx;
                    k->dtdy = s.matrix.dtdy;
                }
                if ((s.what & layer_state_t::eVisibilityChanged) && (s.mask & layer_state_t::eLayerHidden))
                    k->isVisible = !(s.flags & layer_state_t::eLayerHidden);
                if (s.what & layer_state_t::eCropChanged)
                    k->cropRect = s.crop;
            }
        }
        dirty = true;
        pthread_cond_signal(&wasChanged);
        pthread_mutex_unlock(&lockObj);
    }

    virtual void bootFinished()
    {
        boot_finished = true;
        mark_dirty();
        request_size();
    }
    virtual bool authenticateSurfaceTexture(const sp<IGraphicBufferProducer>&) const { return true; }
    virtual void blank(const sp<IBinder>&) {}
    virtual void unblank(const sp<IBinder>&) { mark_dirty(); }

    virtual status_t getDisplayInfo(const sp<IBinder>&, DisplayInfo* info)
    {
        memset(info, 0, sizeof(*info));
        info->w = PHYS_W;
        info->h = PHYS_H;
        info->xdpi = SCREEN_DPI;
        info->ydpi = SCREEN_DPI;
        info->fps = 60;
        info->density = SCREEN_DPI / 160.0f;
        info->orientation = DISPLAY_ORIENTATION_0;
        info->secure = true;
        return NO_ERROR;
    }

    virtual status_t captureScreen(const sp<IBinder>&, const sp<IGraphicBufferProducer>&, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        return INVALID_OPERATION;
    }
};

static int env_int(const char* itemName, int fallback)
{
    const char* val = getenv(itemName);
    int itemCount = val ? atoi(val) : 0;
    return itemCount > 0 ? itemCount : fallback;
}

int main()
{
    signal(SIGPIPE, SIG_IGN);
    const char* hidden = getenv("SURFACE_HIDDEN");
    SCREEN_W = env_int("SCREEN_WIDTH", SCREEN_W);
    SCREEN_H = env_int("SCREEN_HEIGHT", SCREEN_H);
    SCREEN_DPI = env_int("SCREEN_DPI", SCREEN_DPI);
    PHYS_W = SCREEN_W;
    PHYS_H = SCREEN_H;
    yp_set_resized(request_size);
    if (swin_start(PHYS_W, PHYS_H, env_int("WINDOW_WIDTH", PHYS_W), env_int("WINDOW_HEIGHT", PHYS_H), L"Android",
                   !(hidden && *hidden == '1')) != 0)
        return 1;
    sp<ProcessState> process(ProcessState::self());
    process->startThreadPool();
    pthread_t a, b, c;
    pthread_create(&a, NULL, compositor_thread, NULL);
    pthread_create(&b, NULL, vsync_thread, NULL);
    pthread_create(&c, NULL, size_thread, NULL);
    const char* snapshot_path = getenv("SURFACE_FRAME");
    if (snapshot_path) {
        pthread_t writer;
        pthread_create(&writer, NULL, snapshot_writer, (void*) snapshot_path);
    }
    if (defaultServiceManager()->addService(String16("SurfaceFlinger"), new SurfaceService()) != NO_ERROR)
        return 2;
    IPCThreadState::self()->joinThreadPool();
    return 0;
}
