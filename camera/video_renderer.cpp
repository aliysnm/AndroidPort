#include <jni.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <gui/Surface.h>
#include <android_runtime/AndroidRuntime.h>
#include <android_runtime/android_view_Surface.h>
#include <system/window.h>
#include "../audio/video_hook.h"

using namespace android;

namespace {

struct Renderer {
    Video* video;
    int player;
    unsigned generation;
    const VideoSource* source;
};

struct Picture {
    uint32_t* pixels;
    int width;
    int height;
    size_t capacity;
};

bool keep(Picture* picture, const Video* video)
{
    picture->width = video_width(video);
    picture->height = video_height(video);
    size_t size = (size_t) picture->width * picture->height * 4;
    if (size > picture->capacity) {
        uint32_t* pixels = static_cast<uint32_t*>(realloc(picture->pixels, size));
        if (!pixels)
            return false;
        picture->pixels = pixels;
        picture->capacity = size;
    }
    memcpy(picture->pixels, video_pixels(video), size);
    return true;
}

void paint(const Picture& picture, Surface* surface)
{
    ANativeWindow_Buffer target;
    if (surface->lock(&target, NULL) != NO_ERROR)
        return;
    for (int y = 0; y < target.height; y++) {
        const uint32_t* source = picture.pixels + (size_t) (y * picture.height / target.height) * picture.width;
        if (target.format == WINDOW_FORMAT_RGB_565) {
            uint16_t* row = static_cast<uint16_t*>(target.bits) + (size_t) target.stride * y;
            for (int x = 0; x < target.width; x++) {
                uint32_t p = source[x * picture.width / target.width];
                row[x] = (uint16_t) (((p & 0xf8) << 8) | ((p >> 5) & 0x07e0) | ((p >> 19) & 0x1f));
            }
        } else {
            uint32_t* row = static_cast<uint32_t*>(target.bits) + (size_t) target.stride * y;
            for (int x = 0; x < target.width; x++)
                row[x] = source[x * picture.width / target.width];
        }
    }
    surface->unlockAndPost();
}

void disconnect(sp<Surface>& surface)
{
    if (surface != NULL)
        native_window_api_disconnect(surface.get(), NATIVE_WINDOW_API_CPU);
    surface.clear();
}

void play(Renderer* r, JNIEnv* env)
{
    sp<Surface> surface;
    Picture picture = { NULL, 0, 0, 0 };
    unsigned serial = 0;
    long long previous = 0;
    long long next = 0;
    bool waiting = video_next(r->video, &next) != 0;
    bool shown = false;
    bool dirty = false;
    for (;;) {
        long long position = r->source->position(r->player, r->generation);
        if (position < 0)
            break;
        jobject local = NULL;
        if (r->source->surface(env, r->player, r->generation, &serial, &local)) {
            disconnect(surface);
            if (local) {
                surface = android_view_Surface_getSurface(env, local);
                env->DeleteLocalRef(local);
            }
            dirty = true;
        }
        if (position + 300 < previous || position > previous + 1500) {
            video_seek(r->video, position);
            waiting = video_next(r->video, &next) != 0;
            shown = false;
        }
        previous = position;
        if (waiting && (next <= position + 10 || !shown)) {
            if (keep(&picture, r->video)) {
                shown = true;
                dirty = true;
            }
            waiting = video_next(r->video, &next) != 0;
            if (waiting && next <= position)
                continue;
        }
        if (dirty && shown && surface != NULL) {
            paint(picture, surface.get());
            dirty = false;
        }
        usleep(8000);
    }
    disconnect(surface);
    free(picture.pixels);
}

void* run(void* argument)
{
    Renderer* r = static_cast<Renderer*>(argument);
    JavaVM* vm = AndroidRuntime::getJavaVM();
    JNIEnv* env = NULL;
    JavaVMAttachArgs attach = { JNI_VERSION_1_4, "VideoRenderer", NULL };
    if (vm && vm->AttachCurrentThread(&env, &attach) == JNI_OK) {
        play(r, env);
        vm->DetachCurrentThread();
    }
    video_close(r->video);
    delete r;
    return NULL;
}

void start(Video* video, int player, unsigned generation, const VideoSource* source)
{
    Renderer* r = new Renderer();
    r->video = video;
    r->player = player;
    r->generation = generation;
    r->source = source;
    pthread_t thread;
    if (pthread_create(&thread, NULL, run, r)) {
        video_close(video);
        delete r;
        return;
    }
    pthread_detach(thread);
}

}

extern "C" void register_video_renderer(void)
{
    video_renderer_set(start);
}
