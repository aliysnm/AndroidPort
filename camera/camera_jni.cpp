#include <jni.h>
#include <JNIHelp.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <gui/Surface.h>
#include <android_runtime/android_view_Surface.h>
#include <system/window.h>
#include <utils/String8.h>
#include <utils/KeyedVector.h>
#include <SkBitmap.h>
#include <SkColorPriv.h>
#include <SkImageEncoder.h>
#include <SkStream.h>
#include "webcam.h"
#include "recorder.h"

using namespace android;

namespace {

enum {
    MSG_SHUTTER = 0x002,
    MSG_FOCUS = 0x004,
    MSG_PREVIEW_FRAME = 0x010,
    MSG_RAW_IMAGE = 0x080,
    MSG_COMPRESSED_IMAGE = 0x100,
    MSG_RAW_IMAGE_NOTIFY = 0x200
};

const int CAPTURE_WIDTH = 1280;
const int CAPTURE_HEIGHT = 720;
const int BUFFER_LIMIT = 16;

struct Recording;

struct Session {
    Recording* recording;
    JavaVM* vm;
    jobject self;
    jclass clazz;
    jmethodID post;
    Webcam* device;
    pthread_mutex_t mutex;
    pthread_t thread;
    bool running;
    bool stop;
    sp<Surface> surface;
    bool callbackPending;
    bool manualBuffers;
    jbyteArray buffers[BUFFER_LIMIT];
    int bufferCount;
    KeyedVector<String8, String8> parameters;
};

jfieldID contextField;

Session* sessionOf(JNIEnv* env, jobject thiz)
{
    return reinterpret_cast<Session*>(env->GetIntField(thiz, contextField));
}

Session* require(JNIEnv* env, jobject thiz)
{
    Session* s = sessionOf(env, thiz);
    if (!s)
        jniThrowRuntimeException(env, "Method called after release()");
    return s;
}

void post(JNIEnv* env, Session* s, int what, int arg1, jobject object)
{
    env->CallStaticVoidMethod(s->clazz, s->post, s->self, what, arg1, 0, object);
    if (env->ExceptionCheck())
        env->ExceptionClear();
}

void sizeParameter(Session* s, const char* key, int* width, int* height)
{
    pthread_mutex_lock(&s->mutex);
    ssize_t i = s->parameters.indexOfKey(String8(key));
    int w = 0, h = 0;
    if (i >= 0) {
        const char* text = s->parameters.valueAt(i).string();
        const char* cross = strchr(text, 'x');
        if (cross) {
            w = atoi(text);
            h = atoi(cross + 1);
        }
    }
    pthread_mutex_unlock(&s->mutex);
    bool valid = w >= 16 && h >= 16 && w <= 4096 && h <= 4096;
    *width = valid ? w : 640;
    *height = valid ? h : 480;
}

struct Frame {
    uint32_t* pixels;
    int width;
    int height;
};

struct Crop {
    int x, y, width, height;
};

Crop cropFor(const Frame& frame, int width, int height)
{
    Crop c = { 0, 0, frame.width, frame.height };
    if ((long long) frame.width * height > (long long) frame.height * width) {
        c.width = (int) ((long long) frame.height * width / height);
        c.x = (frame.width - c.width) / 2;
    } else {
        c.height = (int) ((long long) frame.width * height / width);
        c.y = (frame.height - c.height) / 2;
    }
    return c;
}

inline uint32_t sample(const Frame& frame, const Crop& c, int x, int y, int width, int height)
{
    return frame.pixels[(size_t) (c.y + y * c.height / height) * frame.width + c.x + x * c.width / width];
}

void draw(const Frame& frame, const ANativeWindow_Buffer& target)
{
    int columns[4096];
    if (target.width <= 0 || target.height <= 0 || target.width > 4096)
        return;
    Crop c = cropFor(frame, target.width, target.height);
    for (int x = 0; x < target.width; x++)
        columns[x] = c.x + (target.width - 1 - x) * c.width / target.width;
    for (int y = 0; y < target.height; y++) {
        const uint32_t* source = frame.pixels + (size_t) (c.y + y * c.height / target.height) * frame.width;
        if (target.format == WINDOW_FORMAT_RGB_565) {
            uint16_t* row = static_cast<uint16_t*>(target.bits) + (size_t) target.stride * y;
            for (int x = 0; x < target.width; x++) {
                uint32_t p = source[columns[x]];
                row[x] = (uint16_t) (((p & 0xf8) << 8) | ((p >> 5) & 0x07e0) | ((p >> 19) & 0x1f));
            }
        } else {
            uint32_t* row = static_cast<uint32_t*>(target.bits) + (size_t) target.stride * y;
            for (int x = 0; x < target.width; x++)
                row[x] = source[columns[x]];
        }
    }
}

inline uint8_t clampByte(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : (uint8_t) v;
}

void toNv21(const Frame& frame, uint8_t* out, int width, int height)
{
    Crop c = cropFor(frame, width, height);
    uint8_t* chroma = out + (size_t) width * height;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            uint32_t p = sample(frame, c, x, y, width, height);
            int r = p & 0xff, g = (p >> 8) & 0xff, b = (p >> 16) & 0xff;
            out[(size_t) y * width + x] = clampByte(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
            if (!(x & 1) && !(y & 1) && x + 1 < width && y / 2 < height / 2) {
                uint8_t* vu = chroma + (size_t) (y / 2) * width + x;
                vu[0] = clampByte(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
                vu[1] = clampByte(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            }
        }
    }
}

jbyteArray toJpeg(JNIEnv* env, const Frame& frame, int width, int height, int quality)
{
    SkBitmap bitmap;
    bitmap.setConfig(SkBitmap::kARGB_8888_Config, width, height);
    if (!bitmap.allocPixels())
        return NULL;
    Crop c = cropFor(frame, width, height);
    for (int y = 0; y < height; y++) {
        SkPMColor* row = bitmap.getAddr32(0, y);
        for (int x = 0; x < width; x++) {
            uint32_t p = sample(frame, c, x, y, width, height);
            row[x] = SkPackARGB32(255, p & 0xff, (p >> 8) & 0xff, (p >> 16) & 0xff);
        }
    }
    SkDynamicMemoryWStream stream;
    if (!SkImageEncoder::EncodeStream(&stream, bitmap, SkImageEncoder::kJPEG_Type, quality))
        return NULL;
    size_t length = stream.getOffset();
    void* data = malloc(length);
    if (!data)
        return NULL;
    stream.copyTo(data);
    jbyteArray array = env->NewByteArray((jsize) length);
    if (array)
        env->SetByteArrayRegion(array, 0, (jsize) length, static_cast<const jbyte*>(data));
    free(data);
    return array;
}

bool allocateFrame(Session* s, Frame* frame)
{
    frame->width = webcam_width(s->device);
    frame->height = webcam_height(s->device);
    frame->pixels = static_cast<uint32_t*>(malloc((size_t) frame->width * frame->height * 4));
    return frame->pixels != NULL;
}

void deliverPreview(JNIEnv* env, Session* s, const Frame& frame)
{
    pthread_mutex_lock(&s->mutex);
    bool wanted = s->callbackPending;
    bool manual = s->manualBuffers;
    jbyteArray buffer = NULL;
    if (wanted && manual && s->bufferCount) {
        buffer = s->buffers[0];
        memmove(s->buffers, s->buffers + 1, --s->bufferCount * sizeof(s->buffers[0]));
    }
    if (wanted && !manual)
        s->callbackPending = false;
    pthread_mutex_unlock(&s->mutex);
    if (!wanted || (manual && !buffer))
        return;

    int width, height;
    sizeParameter(s, "preview-size", &width, &height);
    jsize length = width * height * 3 / 2;
    jbyteArray array = manual ? buffer : env->NewByteArray(length);
    if (array && env->GetArrayLength(array) >= length) {
        jbyte* bytes = env->GetByteArrayElements(array, NULL);
        if (bytes) {
            toNv21(frame, reinterpret_cast<uint8_t*>(bytes), width, height);
            env->ReleaseByteArrayElements(array, bytes, 0);
            post(env, s, MSG_PREVIEW_FRAME, 0, array);
        }
    }
    if (manual)
        env->DeleteGlobalRef(buffer);
    else if (array)
        env->DeleteLocalRef(array);
}

void feedRecording(JNIEnv* env, Session* s, const Frame& frame);

void* previewLoop(void* argument)
{
    Session* s = static_cast<Session*>(argument);
    JNIEnv* env = NULL;
    JavaVMAttachArgs attach = { JNI_VERSION_1_4, "CameraPreview", NULL };
    if (s->vm->AttachCurrentThread(&env, &attach) != JNI_OK)
        return NULL;
    Frame frame;
    unsigned sequence = 0;
    sp<Surface> connected;
    if (allocateFrame(s, &frame)) {
        for (;;) {
            pthread_mutex_lock(&s->mutex);
            bool stop = s->stop;
            sp<Surface> surface = s->surface;
            pthread_mutex_unlock(&s->mutex);
            if (stop)
                break;
            int result = webcam_read(s->device, frame.pixels, &sequence, 200);
            if (result < 0)
                break;
            if (!result)
                continue;
            if (connected != surface) {
                if (connected != NULL)
                    native_window_api_disconnect(connected.get(), NATIVE_WINDOW_API_CPU);
                connected = surface;
            }
            if (surface != NULL) {
                ANativeWindow_Buffer target;
                if (surface->lock(&target, NULL) == NO_ERROR) {
                    draw(frame, target);
                    surface->unlockAndPost();
                }
            }
            deliverPreview(env, s, frame);
            feedRecording(env, s, frame);
        }
        free(frame.pixels);
    }
    if (connected != NULL)
        native_window_api_disconnect(connected.get(), NATIVE_WINDOW_API_CPU);
    connected.clear();
    s->vm->DetachCurrentThread();
    return NULL;
}

bool beginPreview(JNIEnv* env, Session* s)
{
    if (s->running)
        return true;
    s->stop = false;
    if (pthread_create(&s->thread, NULL, previewLoop, s)) {
        jniThrowRuntimeException(env, "startPreview failed");
        return false;
    }
    s->running = true;
    return true;
}

void stopPreviewThread(Session* s)
{
    if (!s->running)
        return;
    pthread_mutex_lock(&s->mutex);
    s->stop = true;
    pthread_mutex_unlock(&s->mutex);
    pthread_join(s->thread, NULL);
    s->running = false;
}

void dropBuffers(JNIEnv* env, Session* s)
{
    pthread_mutex_lock(&s->mutex);
    for (int i = 0; i < s->bufferCount; i++)
        env->DeleteGlobalRef(s->buffers[i]);
    s->bufferCount = 0;
    pthread_mutex_unlock(&s->mutex);
}

void defaults(Session* s)
{
    static const char* const table[][2] = {
        { "preview-size", "640x480" }, { "preview-size-values", "1280x720,640x480" },
        { "picture-size", "1280x720" }, { "picture-size-values", "1280x720,640x480" },
        { "video-size", "640x480" }, { "video-size-values", "1280x720,640x480" },
        { "preferred-preview-size-for-video", "640x480" },
        { "preview-format", "yuv420sp" }, { "preview-format-values", "yuv420sp" },
        { "picture-format", "jpeg" }, { "picture-format-values", "jpeg" },
        { "preview-frame-rate", "30" }, { "preview-frame-rate-values", "15,30" },
        { "preview-fps-range", "15000,30000" }, { "preview-fps-range-values", "(15000,30000)" },
        { "focus-mode", "auto" }, { "focus-mode-values", "auto,infinity" },
        { "jpeg-quality", "90" }, { "jpeg-thumbnail-width", "0" }, { "jpeg-thumbnail-height", "0" },
        { "jpeg-thumbnail-size-values", "0x0" }, { "rotation", "0" },
        { "focal-length", "3.5" }, { "horizontal-view-angle", "62" }, { "vertical-view-angle", "37" },
        { "exposure-compensation", "0" }, { "max-exposure-compensation", "0" }, { "min-exposure-compensation", "0" },
        { "exposure-compensation-step", "0" }, { "zoom-supported", "false" }, { "video-snapshot-supported", "false" },
        { "max-num-focus-areas", "0" }, { "max-num-metering-areas", "0" }, { "max-num-detected-faces-hw", "0" },
        { "max-num-detected-faces-sw", "0" }
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
        s->parameters.add(String8(table[i][0]), String8(table[i][1]));
}

jint numberOfCameras(JNIEnv*, jclass)
{
    int count = webcam_count();
    return count > 0 ? count : 1;
}

void cameraInfo(JNIEnv* env, jclass, jint id, jobject info)
{
    jclass type = env->GetObjectClass(info);
    env->SetIntField(info, env->GetFieldID(type, "facing", "I"), id == 0 ? 0 : 1);
    env->SetIntField(info, env->GetFieldID(type, "orientation", "I"), 0);
}

void setup(JNIEnv* env, jobject thiz, jobject weakThis, jint id, jstring)
{
    Webcam* device = webcam_open(id, CAPTURE_WIDTH, CAPTURE_HEIGHT);
    if (!device) {
        jniThrowRuntimeException(env, "Fail to connect to camera service");
        return;
    }
    Session* s = new Session();
    env->GetJavaVM(&s->vm);
    jclass type = env->GetObjectClass(thiz);
    s->clazz = static_cast<jclass>(env->NewGlobalRef(type));
    s->self = env->NewGlobalRef(weakThis);
    s->post = env->GetStaticMethodID(type, "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V");
    s->device = device;
    s->running = false;
    s->stop = false;
    s->callbackPending = false;
    s->manualBuffers = false;
    s->bufferCount = 0;
    s->recording = NULL;
    pthread_mutex_init(&s->mutex, NULL);
    defaults(s);
    env->SetIntField(thiz, contextField, reinterpret_cast<jint>(s));
}

void release(JNIEnv* env, jobject thiz)
{
    Session* s = sessionOf(env, thiz);
    if (!s)
        return;
    env->SetIntField(thiz, contextField, 0);
    stopPreviewThread(s);
    dropBuffers(env, s);
    webcam_close(s->device);
    env->DeleteGlobalRef(s->self);
    env->DeleteGlobalRef(s->clazz);
    pthread_mutex_destroy(&s->mutex);
    delete s;
}

void setPreviewSurface(JNIEnv* env, jobject thiz, jobject surface)
{
    Session* s = require(env, thiz);
    if (!s)
        return;
    sp<Surface> target;
    if (surface)
        target = android_view_Surface_getSurface(env, surface);
    pthread_mutex_lock(&s->mutex);
    s->surface = target;
    pthread_mutex_unlock(&s->mutex);
}

void setPreviewTexture(JNIEnv* env, jobject thiz, jobject)
{
    require(env, thiz);
}

void startPreview(JNIEnv* env, jobject thiz)
{
    Session* s = require(env, thiz);
    if (s)
        beginPreview(env, s);
}

void stopPreview(JNIEnv* env, jobject thiz)
{
    Session* s = sessionOf(env, thiz);
    if (s)
        stopPreviewThread(s);
}

jboolean previewEnabled(JNIEnv* env, jobject thiz)
{
    Session* s = sessionOf(env, thiz);
    return s && s->running;
}

void setHasPreviewCallback(JNIEnv* env, jobject thiz, jboolean installed, jboolean manual)
{
    Session* s = sessionOf(env, thiz);
    if (!s)
        return;
    pthread_mutex_lock(&s->mutex);
    s->callbackPending = installed;
    s->manualBuffers = manual;
    pthread_mutex_unlock(&s->mutex);
}

void addCallbackBuffer(JNIEnv* env, jobject thiz, jbyteArray buffer, jint type)
{
    Session* s = require(env, thiz);
    if (!s || !buffer || type != MSG_PREVIEW_FRAME)
        return;
    pthread_mutex_lock(&s->mutex);
    if (s->bufferCount < BUFFER_LIMIT)
        s->buffers[s->bufferCount++] = static_cast<jbyteArray>(env->NewGlobalRef(buffer));
    pthread_mutex_unlock(&s->mutex);
}

void autoFocus(JNIEnv* env, jobject thiz)
{
    Session* s = require(env, thiz);
    if (s)
        post(env, s, MSG_FOCUS, 1, NULL);
}

void takePicture(JNIEnv* env, jobject thiz, jint messages)
{
    Session* s = require(env, thiz);
    if (!s)
        return;
    stopPreviewThread(s);
    Frame frame;
    unsigned sequence = 0;
    jbyteArray picture = NULL;
    if (allocateFrame(s, &frame)) {
        if (webcam_read(s->device, frame.pixels, &sequence, 2000) == 1) {
            int width, height;
            sizeParameter(s, "picture-size", &width, &height);
            pthread_mutex_lock(&s->mutex);
            ssize_t i = s->parameters.indexOfKey(String8("jpeg-quality"));
            int quality = i >= 0 ? atoi(s->parameters.valueAt(i).string()) : 90;
            pthread_mutex_unlock(&s->mutex);
            picture = toJpeg(env, frame, width, height, quality > 0 && quality <= 100 ? quality : 90);
        }
        free(frame.pixels);
    }
    if (!picture) {
        jniThrowRuntimeException(env, "takePicture failed");
        return;
    }
    if (messages & MSG_SHUTTER)
        post(env, s, MSG_SHUTTER, 0, NULL);
    if (messages & MSG_RAW_IMAGE)
        post(env, s, MSG_RAW_IMAGE, 0, NULL);
    if (messages & MSG_RAW_IMAGE_NOTIFY)
        post(env, s, MSG_RAW_IMAGE_NOTIFY, 0, NULL);
    if (messages & MSG_COMPRESSED_IMAGE)
        post(env, s, MSG_COMPRESSED_IMAGE, 0, picture);
}

void setParameters(JNIEnv* env, jobject thiz, jstring text)
{
    Session* s = require(env, thiz);
    if (!s || !text)
        return;
    const char* chars = env->GetStringUTFChars(text, NULL);
    if (!chars)
        return;
    pthread_mutex_lock(&s->mutex);
    for (const char* p = chars; *p;) {
        const char* end = strchr(p, ';');
        if (!end)
            end = p + strlen(p);
        const char* equals = static_cast<const char*>(memchr(p, '=', end - p));
        if (equals) {
            String8 key(p, equals - p);
            String8 value(equals + 1, end - equals - 1);
            s->parameters.replaceValueFor(key, value);
            if (s->parameters.indexOfKey(key) < 0)
                s->parameters.add(key, value);
        }
        p = *end ? end + 1 : end;
    }
    pthread_mutex_unlock(&s->mutex);
    env->ReleaseStringUTFChars(text, chars);
}

jstring getParameters(JNIEnv* env, jobject thiz)
{
    Session* s = require(env, thiz);
    if (!s)
        return NULL;
    String8 all;
    pthread_mutex_lock(&s->mutex);
    for (size_t i = 0; i < s->parameters.size(); i++) {
        if (i)
            all.append(";");
        all.append(s->parameters.keyAt(i));
        all.append("=");
        all.append(s->parameters.valueAt(i));
    }
    pthread_mutex_unlock(&s->mutex);
    return env->NewStringUTF(all.string());
}

jboolean enableShutterSound(JNIEnv*, jobject, jboolean) { return JNI_TRUE; }
void ignore(JNIEnv*, jobject) {}
void ignoreInt(JNIEnv*, jobject, jint) {}
void ignoreSurface(JNIEnv*, jobject, jobject) {}

JNINativeMethod methods[] = {
    { "getNumberOfCameras", "()I", (void*) numberOfCameras },
    { "_getCameraInfo", "(ILandroid/hardware/Camera$CameraInfo;)V", (void*) cameraInfo },
    { "native_setup", "(Ljava/lang/Object;ILjava/lang/String;)V", (void*) setup },
    { "native_release", "()V", (void*) release },
    { "setPreviewDisplay", "(Landroid/view/Surface;)V", (void*) setPreviewSurface },
    { "setPreviewTexture", "(Landroid/graphics/SurfaceTexture;)V", (void*) setPreviewTexture },
    { "setPreviewCallbackSurface", "(Landroid/view/Surface;)V", (void*) ignoreSurface },
    { "startPreview", "()V", (void*) startPreview },
    { "_stopPreview", "()V", (void*) stopPreview },
    { "previewEnabled", "()Z", (void*) previewEnabled },
    { "setHasPreviewCallback", "(ZZ)V", (void*) setHasPreviewCallback },
    { "_addCallbackBuffer", "([BI)V", (void*) addCallbackBuffer },
    { "native_autoFocus", "()V", (void*) autoFocus },
    { "native_cancelAutoFocus", "()V", (void*) ignore },
    { "native_takePicture", "(I)V", (void*) takePicture },
    { "native_setParameters", "(Ljava/lang/String;)V", (void*) setParameters },
    { "native_getParameters", "()Ljava/lang/String;", (void*) getParameters },
    { "enableFocusMoveCallback", "(I)V", (void*) ignoreInt },
    { "setDisplayOrientation", "(I)V", (void*) ignoreInt },
    { "_enableShutterSound", "(Z)Z", (void*) enableShutterSound },
    { "_startFaceDetection", "(I)V", (void*) ignoreInt },
    { "_stopFaceDetection", "()V", (void*) ignore },
    { "startSmoothZoom", "(I)V", (void*) ignoreInt },
    { "stopSmoothZoom", "()V", (void*) ignore },
    { "lock", "()V", (void*) ignore },
    { "unlock", "()V", (void*) ignore },
    { "reconnect", "()V", (void*) ignore },
};

const int QUALITY_LEVELS[] = { 70, 80, 90 };

void initialize(JNIEnv*, jclass) {}

jint qualityLevelCount(JNIEnv*, jclass, jint) { return 3; }

jint qualityLevel(JNIEnv*, jclass, jint, jint index)
{
    return index >= 0 && index < 3 ? QUALITY_LEVELS[index] : QUALITY_LEVELS[2];
}

bool profileSize(int quality, int* width, int* height)
{
    int base = quality >= 1000 ? quality - 1000 : quality;
    if (base == 0 || base == 4) {
        *width = 640;
        *height = 480;
        return true;
    }
    if (base == 1 || base == 5) {
        *width = 1280;
        *height = 720;
        return true;
    }
    return false;
}

jboolean hasProfile(JNIEnv*, jclass, jint, jint quality)
{
    int width, height;
    return profileSize(quality, &width, &height);
}

jobject profile(JNIEnv* env, jclass type, jint, jint quality)
{
    int width, height;
    if (!profileSize(quality, &width, &height))
        return NULL;
    jmethodID create = env->GetMethodID(type, "<init>", "(IIIIIIIIIIII)V");
    if (!create)
        return NULL;
    return env->NewObject(type, create, 30, quality, 2, 2, width * height * 8, 30, width, height, 3, 96000, 44100, 1);
}

const int RECORDER_INFO = 200;
const int RECORDER_MAX_DURATION = 800;
const int RECORDER_MAX_SIZE = 801;

struct Recording {
    jclass clazz;
    jmethodID post;
    jobject self;
    jobject camera;
    Recorder* recorder;
    int file;
    jlong offset;
    bool video;
    bool audio;
    int width;
    int height;
    int fps;
    int bitrate;
    int maxDuration;
    jlong maxSize;
    bool notified;
};

jfieldID recordingField;

Recording* recordingOf(JNIEnv* env, jobject thiz)
{
    return reinterpret_cast<Recording*>(env->GetIntField(thiz, recordingField));
}

void attachRecording(JNIEnv* env, Recording* r)
{
    Session* s = r->camera ? sessionOf(env, r->camera) : NULL;
    if (!s)
        return;
    pthread_mutex_lock(&s->mutex);
    s->recording = r;
    pthread_mutex_unlock(&s->mutex);
}

void detachRecording(JNIEnv* env, Recording* r)
{
    Session* s = r->camera ? sessionOf(env, r->camera) : NULL;
    if (!s)
        return;
    pthread_mutex_lock(&s->mutex);
    if (s->recording == r)
        s->recording = NULL;
    pthread_mutex_unlock(&s->mutex);
}

void closeOutput(Recording* r)
{
    if (r->file >= 0)
        close(r->file);
    r->file = -1;
}

void discardRecording(JNIEnv* env, Recording* r)
{
    detachRecording(env, r);
    if (r->recorder)
        recorder_stop(r->recorder, NULL, NULL);
    r->recorder = NULL;
    closeOutput(r);
    if (r->camera)
        env->DeleteGlobalRef(r->camera);
    r->camera = NULL;
    r->video = false;
    r->audio = false;
    r->maxDuration = 0;
    r->maxSize = 0;
}

void recorderSetup(JNIEnv* env, jobject thiz, jobject weakThis, jstring)
{
    Recording* r = static_cast<Recording*>(calloc(1, sizeof(Recording)));
    if (!r) {
        jniThrowRuntimeException(env, "Out of memory");
        return;
    }
    jclass type = env->GetObjectClass(thiz);
    r->clazz = static_cast<jclass>(env->NewGlobalRef(type));
    r->post = env->GetStaticMethodID(type, "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V");
    r->self = env->NewGlobalRef(weakThis);
    r->file = -1;
    r->width = 640;
    r->height = 480;
    r->fps = 30;
    r->bitrate = 2500000;
    env->SetIntField(thiz, recordingField, reinterpret_cast<jint>(r));
}

void recorderRelease(JNIEnv* env, jobject thiz)
{
    Recording* r = recordingOf(env, thiz);
    if (!r)
        return;
    env->SetIntField(thiz, recordingField, 0);
    discardRecording(env, r);
    env->DeleteGlobalRef(r->self);
    env->DeleteGlobalRef(r->clazz);
    free(r);
}

void recorderReset(JNIEnv* env, jobject thiz)
{
    Recording* r = recordingOf(env, thiz);
    if (r)
        discardRecording(env, r);
}

void recorderFile(JNIEnv* env, jobject thiz, jobject descriptor, jlong offset, jlong)
{
    Recording* r = recordingOf(env, thiz);
    if (!r || !descriptor)
        return;
    closeOutput(r);
    r->file = dup(jniGetFDFromFileDescriptor(env, descriptor));
    r->offset = offset;
    if (r->file < 0)
        jniThrowException(env, "java/io/IOException", "setOutputFile failed");
}

void recorderParameter(JNIEnv* env, jobject thiz, jstring text)
{
    Recording* r = recordingOf(env, thiz);
    if (!r || !text)
        return;
    const char* chars = env->GetStringUTFChars(text, NULL);
    if (!chars)
        return;
    static const char key[] = "video-param-encoding-bitrate=";
    if (!strncmp(chars, key, sizeof(key) - 1))
        r->bitrate = atoi(chars + sizeof(key) - 1);
    env->ReleaseStringUTFChars(text, chars);
}

void recorderCamera(JNIEnv* env, jobject thiz, jobject camera)
{
    Recording* r = recordingOf(env, thiz);
    if (!r)
        return;
    if (r->camera)
        env->DeleteGlobalRef(r->camera);
    r->camera = camera ? env->NewGlobalRef(camera) : NULL;
}

void recorderVideoSource(JNIEnv* env, jobject thiz, jint)
{
    Recording* r = recordingOf(env, thiz);
    if (r)
        r->video = true;
}

void recorderAudioSource(JNIEnv* env, jobject thiz, jint)
{
    Recording* r = recordingOf(env, thiz);
    if (r)
        r->audio = true;
}

void recorderRate(JNIEnv* env, jobject thiz, jint fps)
{
    Recording* r = recordingOf(env, thiz);
    if (r && fps > 0)
        r->fps = fps;
}

void recorderSize(JNIEnv* env, jobject thiz, jint width, jint height)
{
    Recording* r = recordingOf(env, thiz);
    if (r && width > 0 && height > 0) {
        r->width = width;
        r->height = height;
    }
}

void recorderDuration(JNIEnv* env, jobject thiz, jint milliseconds)
{
    Recording* r = recordingOf(env, thiz);
    if (r)
        r->maxDuration = milliseconds;
}

void recorderLimit(JNIEnv* env, jobject thiz, jlong bytes)
{
    Recording* r = recordingOf(env, thiz);
    if (r)
        r->maxSize = bytes;
}

void recorderIgnoreInt(JNIEnv*, jobject, jint) {}

jint recorderAmplitude(JNIEnv* env, jobject thiz)
{
    Recording* r = recordingOf(env, thiz);
    return r && r->recorder ? recorder_amplitude(r->recorder) : 0;
}

void recorderStart(JNIEnv* env, jobject thiz)
{
    Recording* r = recordingOf(env, thiz);
    if (!r || r->recorder || r->file < 0 || (!r->video && !r->audio)) {
        jniThrowException(env, "java/lang/IllegalStateException", NULL);
        return;
    }
    Session* s = r->video && r->camera ? sessionOf(env, r->camera) : NULL;
    if (r->video && !s) {
        jniThrowRuntimeException(env, "start failed: no camera");
        return;
    }
    r->recorder = recorder_start(r->video ? r->width : 0, r->video ? r->height : 0, r->fps, r->bitrate, r->audio);
    if (!r->recorder) {
        jniThrowRuntimeException(env, "start failed");
        return;
    }
    r->notified = false;
    if (r->video) {
        attachRecording(env, r);
        beginPreview(env, s);
    }
}

int writeOutput(void* context, const void* data, size_t size)
{
    int file = static_cast<Recording*>(context)->file;
    const char* bytes = static_cast<const char*>(data);
    while (size) {
        int written = write(file, bytes, size);
        if (written <= 0)
            return 0;
        bytes += written;
        size -= written;
    }
    return 1;
}

void recorderStop(JNIEnv* env, jobject thiz)
{
    Recording* r = recordingOf(env, thiz);
    if (!r || !r->recorder) {
        jniThrowException(env, "java/lang/IllegalStateException", NULL);
        return;
    }
    detachRecording(env, r);
    bool saved = lseek(r->file, static_cast<off_t>(r->offset), SEEK_SET) >= 0 && recorder_stop(r->recorder, writeOutput, r);
    r->recorder = NULL;
    if (saved) {
        off_t end = lseek(r->file, 0, SEEK_CUR);
        if (end > 0)
            ftruncate(r->file, end);
    }
    closeOutput(r);
    if (!saved)
        jniThrowRuntimeException(env, "stop failed");
}

jint noCodecs(JNIEnv*, jclass) { return 0; }
jint noCodec(JNIEnv*, jclass, jint) { return 0; }
jobject noCapability(JNIEnv*, jclass, jint) { return NULL; }

JNINativeMethod decoderMethods[] = {
    { "native_init", "()V", (void*) initialize },
    { "native_get_num_video_decoders", "()I", (void*) noCodecs },
    { "native_get_video_decoder_type", "(I)I", (void*) noCodec },
    { "native_get_num_audio_decoders", "()I", (void*) noCodecs },
    { "native_get_audio_decoder_type", "(I)I", (void*) noCodec },
};

JNINativeMethod encoderMethods[] = {
    { "native_init", "()V", (void*) initialize },
    { "native_get_num_file_formats", "()I", (void*) noCodecs },
    { "native_get_file_format", "(I)I", (void*) noCodec },
    { "native_get_num_video_encoders", "()I", (void*) noCodecs },
    { "native_get_video_encoder_cap", "(I)Landroid/media/EncoderCapabilities$VideoEncoderCap;", (void*) noCapability },
    { "native_get_num_audio_encoders", "()I", (void*) noCodecs },
    { "native_get_audio_encoder_cap", "(I)Landroid/media/EncoderCapabilities$AudioEncoderCap;", (void*) noCapability },
};

JNINativeMethod qualityMethods[] = {
    { "native_init", "()V", (void*) initialize },
    { "native_get_num_image_encoding_quality_levels", "(I)I", (void*) qualityLevelCount },
    { "native_get_image_encoding_quality_level", "(II)I", (void*) qualityLevel },
};

JNINativeMethod profileMethods[] = {
    { "native_init", "()V", (void*) initialize },
    { "native_has_camcorder_profile", "(II)Z", (void*) hasProfile },
    { "native_get_camcorder_profile", "(II)Landroid/media/CamcorderProfile;", (void*) profile },
};

JNINativeMethod recorderMethods[] = {
    { "native_init", "()V", (void*) initialize },
    { "native_setup", "(Ljava/lang/Object;Ljava/lang/String;)V", (void*) recorderSetup },
    { "native_finalize", "()V", (void*) recorderRelease },
    { "native_reset", "()V", (void*) recorderReset },
    { "release", "()V", (void*) recorderRelease },
    { "_prepare", "()V", (void*) ignore },
    { "_setOutputFile", "(Ljava/io/FileDescriptor;JJ)V", (void*) recorderFile },
    { "setParameter", "(Ljava/lang/String;)V", (void*) recorderParameter },
    { "setCamera", "(Landroid/hardware/Camera;)V", (void*) recorderCamera },
    { "setAudioEncoder", "(I)V", (void*) recorderIgnoreInt },
    { "setAudioSource", "(I)V", (void*) recorderAudioSource },
    { "setOutputFormat", "(I)V", (void*) recorderIgnoreInt },
    { "setVideoEncoder", "(I)V", (void*) recorderIgnoreInt },
    { "setVideoFrameRate", "(I)V", (void*) recorderRate },
    { "setVideoSource", "(I)V", (void*) recorderVideoSource },
    { "setMaxDuration", "(I)V", (void*) recorderDuration },
    { "setMaxFileSize", "(J)V", (void*) recorderLimit },
    { "setVideoSize", "(II)V", (void*) recorderSize },
    { "getMaxAmplitude", "()I", (void*) recorderAmplitude },
    { "start", "()V", (void*) recorderStart },
    { "stop", "()V", (void*) recorderStop },
};

void feedRecording(JNIEnv* env, Session* s, const Frame& frame)
{
    jobject target = NULL;
    jclass clazz = NULL;
    jmethodID method = NULL;
    int reason = 0;
    pthread_mutex_lock(&s->mutex);
    Recording* r = s->recording;
    if (r && r->recorder) {
        recorder_frame(r->recorder, frame.pixels, frame.width, frame.height);
        long long elapsed = recorder_elapsed_ms(r->recorder);
        if (!r->notified && r->maxDuration > 0 && elapsed >= r->maxDuration)
            reason = RECORDER_MAX_DURATION;
        else if (!r->notified && r->maxSize > 0 && elapsed * (r->bitrate / 8 + 12000) / 1000 >= r->maxSize)
            reason = RECORDER_MAX_SIZE;
        if (reason) {
            r->notified = true;
            target = env->NewLocalRef(r->self);
            clazz = r->clazz;
            method = r->post;
        }
    }
    pthread_mutex_unlock(&s->mutex);
    if (!target)
        return;
    env->CallStaticVoidMethod(clazz, method, target, RECORDER_INFO, reason, 0, NULL);
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(target);
}

}

extern "C" void register_video_renderer(void);

extern "C" int register_webcam_camera(JNIEnv* env)
{
    register_video_renderer();
    if (jniRegisterNativeMethods(env, "android/media/MediaRecorder", recorderMethods, sizeof(recorderMethods) / sizeof(recorderMethods[0])) < 0)
        return -1;
    jclass recorder = env->FindClass("android/media/MediaRecorder");
    if (!recorder)
        return -1;
    recordingField = env->GetFieldID(recorder, "mNativeContext", "I");
    if (!recordingField)
        return -1;
    jclass type = env->FindClass("android/hardware/Camera");
    if (!type)
        return -1;
    contextField = env->GetFieldID(type, "mNativeContext", "I");
    if (!contextField)
        return -1;
    if (jniRegisterNativeMethods(env, "android/media/DecoderCapabilities", decoderMethods, sizeof(decoderMethods) / sizeof(decoderMethods[0])) < 0
        || jniRegisterNativeMethods(env, "android/media/EncoderCapabilities", encoderMethods, sizeof(encoderMethods) / sizeof(encoderMethods[0])) < 0
        || jniRegisterNativeMethods(env, "android/media/CameraProfile", qualityMethods, sizeof(qualityMethods) / sizeof(qualityMethods[0])) < 0
        || jniRegisterNativeMethods(env, "android/media/CamcorderProfile", profileMethods, sizeof(profileMethods) / sizeof(profileMethods[0])) < 0)
        return -1;
    return jniRegisterNativeMethods(env, "android/hardware/Camera", methods, sizeof(methods) / sizeof(methods[0]));
}
