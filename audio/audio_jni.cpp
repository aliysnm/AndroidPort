#include <jni.h>
#include <JNIHelp.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"
#include "tags.h"
#include "video_hook.h"

#define MAX_RECORDS 256
#define MAX_SAMPLES 256
#define MAX_STREAMS 32
#define RAW_LIMIT (256u * 1024u * 1024u)

#define EVENT_PREPARED 1
#define EVENT_PLAYBACK_COMPLETE 2
#define EVENT_SEEK_COMPLETE 4
#define EVENT_VIDEO_SIZE 5
#define EVENT_ERROR 100
#define EVENT_SAMPLE_LOADED 1

enum { KIND_PLAYER = 1, KIND_POOL = 2 };

typedef struct AudioStream {
    int ident;
    AudioTest* audio;
    int priority;
    int paused;
} AudioStream;

typedef struct Obj {
    int kind;
    int ident;
    jobject weakRef;

    AudioTest* audio;
    AudioData* payload;
    char* addr;
    uint8_t* raw;
    size_t raw_size;
    int loop;
    int auto_loop;
    float leftSide;
    float rightSide;
    int stream_type;
    int session;
    int ready;
    unsigned epoch;
    int nextItem;

    jobject surface;
    unsigned surface_serial;
    unsigned video_generation;
    int video_width;
    int video_height;

    AudioData* sampleList[MAX_SAMPLES];
    AudioStream streams[MAX_STREAMS];
    int maxVal;
    int next_sample;
    int next_stream;
} Obj;

typedef struct Event {
    struct Event* nextItem;
    int ident;
    int ne;
    int arg1;
    int arg2;
} Event;

static pthread_mutex_t lockObj = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t event_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t event_cond = PTHREAD_COND_INITIALIZER;
static Obj* objs[MAX_RECORDS];
static Event* first_event;
static Event* last_event;
static JavaVM* jvm;
static int dispatcher_running;
static int last_id;
static int last_session = 1;

static jfieldID player_field;
static jclass player_class;
static jmethodID player_post_event;
static jfieldID pool_field;
static jclass pool_class;
static jmethodID pool_post_event;

static void push_event(int ident, int ne, int arg1, int arg2)
{
    Event* o = (Event*) calloc(1, sizeof(*o));
    if (!o)
        return;
    o->ident = ident;
    o->ne = ne;
    o->arg1 = arg1;
    o->arg2 = arg2;
    pthread_mutex_lock(&event_mutex);
    if (last_event)
        last_event->nextItem = o;
    else
        first_event = o;
    last_event = o;
    pthread_cond_signal(&event_cond);
    pthread_mutex_unlock(&event_mutex);
}

static void on_playback_done(int ident)
{
    push_event(ident, EVENT_PLAYBACK_COMPLETE, 0, 0);
}

static Obj* find_obj(int ident, int kind)
{
    Obj* n = ident > 0 ? objs[ident % MAX_RECORDS] : NULL;
    return n && n->ident == ident && n->kind == kind ? n : NULL;
}

static void* dispatcher(void*)
{
    JNIEnv* env = NULL;
    if (jvm->AttachCurrentThreadAsDaemon(&env, NULL) != JNI_OK)
        return NULL;
    for (;;) {
        Event* o;
        Obj* n;
        jobject local = NULL;
        int kind = 0;
        pthread_mutex_lock(&event_mutex);
        while (!first_event)
            pthread_cond_wait(&event_cond, &event_mutex);
        o = first_event;
        first_event = o->nextItem;
        if (!first_event)
            last_event = NULL;
        pthread_mutex_unlock(&event_mutex);
        pthread_mutex_lock(&lockObj);
        n = objs[o->ident % MAX_RECORDS];
        if (n && n->ident == o->ident) {
            kind = n->kind;
            local = env->NewLocalRef(n->weakRef);
            if (kind == KIND_PLAYER && o->ne == EVENT_PLAYBACK_COMPLETE && n->nextItem) {
                Obj* s = find_obj(n->nextItem, KIND_PLAYER);
                if (s && s->audio && s->ready)
                    audio_start(s->audio);
                n->nextItem = 0;
            }
        }
        pthread_mutex_unlock(&lockObj);
        if (local) {
            if (kind == KIND_PLAYER)
                env->CallStaticVoidMethod(player_class, player_post_event, local, o->ne, o->arg1, o->arg2, NULL);
            else
                env->CallStaticVoidMethod(pool_class, pool_post_event, local, o->ne, o->arg1, o->arg2, NULL);
            if (env->ExceptionCheck())
                env->ExceptionClear();
            env->DeleteLocalRef(local);
        }
        free(o);
    }
    return NULL;
}

static void start_dispatcher(JNIEnv* env)
{
    pthread_t thread;
    pthread_mutex_lock(&lockObj);
    if (!dispatcher_running && env->GetJavaVM(&jvm) == JNI_OK && pthread_create(&thread, NULL, dispatcher, NULL) == 0) {
        pthread_detach(thread);
        dispatcher_running = 1;
    }
    pthread_mutex_unlock(&lockObj);
}

static int add_obj(JNIEnv* env, Obj* n, jobject weakRef)
{
    int i;
    start_dispatcher(env);
    pthread_mutex_lock(&lockObj);
    for (i = 0; i < MAX_RECORDS; i++) {
        int ident = ++last_id;
        if (!objs[ident % MAX_RECORDS]) {
            n->ident = ident;
            n->weakRef = env->NewGlobalRef(weakRef);
            objs[ident % MAX_RECORDS] = n;
            pthread_mutex_unlock(&lockObj);
            return ident;
        }
    }
    pthread_mutex_unlock(&lockObj);
    return 0;
}

static uint8_t* read_from_file(int fd, jlong startMark, jlong dataLen, size_t* span)
{
    struct stat info;
    jlong remaining;
    uint8_t* payload;
    size_t total = 0;
    if (fstat(fd, &info) || startMark < 0 || startMark >= (jlong) info.st_size)
        return NULL;
    remaining = (jlong) info.st_size - startMark;
    if (dataLen >= 0 && dataLen < remaining)
        remaining = dataLen;
    if (remaining <= 0 || remaining > (jlong) RAW_LIMIT || lseek(fd, (off_t) startMark, SEEK_SET) < 0)
        return NULL;
    payload = (uint8_t*) malloc((size_t) remaining);
    if (!payload)
        return NULL;
    while (total < (size_t) remaining) {
        int n = read(fd, payload + total, (size_t) remaining - total);
        if (n <= 0)
            break;
        total += (size_t) n;
    }
    *span = total;
    return payload;
}

static uint8_t* read_from_path(const char* file_path, size_t* span)
{
    uint8_t* payload;
    int fd;
    if (!strncmp(file_path, "file://", 7))
        file_path += 7;
    fd = open(file_path, O_RDONLY);
    if (fd < 0)
        return NULL;
    payload = read_from_file(fd, 0, -1, span);
    close(fd);
    return payload;
}

static int is_http_url(const char* file_path)
{
    return !strncmp(file_path, "http://", 7) || !strncmp(file_path, "https://", 8) || !strncmp(file_path, "rtsp://", 7);
}

static Obj* mediaPlayer(JNIEnv* env, jobject obj)
{
    return find_obj(env->GetIntField(obj, player_field), KIND_PLAYER);
}

static void release_source(Obj* n)
{
    audio_close(n->audio);
    audio_data_release(n->payload);
    free(n->addr);
    free(n->raw);
    n->audio = NULL;
    n->payload = NULL;
    n->addr = NULL;
    n->raw = NULL;
    n->raw_size = 0;
    n->ready = 0;
    n->video_width = 0;
    n->video_height = 0;
    n->epoch++;
}

static void player_native_init(JNIEnv* env, jclass clsRef)
{
    player_class = (jclass) env->NewGlobalRef(clsRef);
    player_field = env->GetFieldID(clsRef, "mNativeContext", "I");
    player_post_event = env->GetStaticMethodID(clsRef, "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V");
}

static void player_setup(JNIEnv* env, jobject obj, jobject weakRef)
{
    Obj* n = (Obj*) calloc(1, sizeof(*n));
    int ident;
    if (!n)
        return;
    n->kind = KIND_PLAYER;
    n->leftSide = n->rightSide = 1.0f;
    n->stream_type = 3;
    n->session = __sync_add_and_fetch(&last_session, 1);
    ident = add_obj(env, n, weakRef);
    if (!ident) {
        free(n);
        jniThrowException(env, "java/lang/RuntimeException", "Out of media players");
        return;
    }
    env->SetIntField(obj, player_field, ident);
}

static void player_set_source_file(JNIEnv* env, jobject obj, jobject desc, jlong startMark, jlong dataLen)
{
    Obj* n = mediaPlayer(env, obj);
    uint8_t* raw;
    size_t span = 0;
    if (!n) {
        jniThrowException(env, "java/lang/IllegalStateException", NULL);
        return;
    }
    raw = read_from_file(jniGetFDFromFileDescriptor(env, desc), startMark, dataLen, &span);
    if (!raw) {
        jniThrowException(env, "java/io/IOException", "setDataSourceFD failed");
        return;
    }
    pthread_mutex_lock(&lockObj);
    release_source(n);
    n->raw = raw;
    n->raw_size = span;
    pthread_mutex_unlock(&lockObj);
}

static void player_set_source_path(JNIEnv* env, jobject obj, jstring file_path, jobjectArray, jobjectArray)
{
    Obj* n = mediaPlayer(env, obj);
    const char* textStr;
    uint8_t* raw = NULL;
    char* addr = NULL;
    size_t span = 0;
    if (!n || !file_path) {
        jniThrowException(env, "java/lang/IllegalStateException", NULL);
        return;
    }
    textStr = env->GetStringUTFChars(file_path, NULL);
    if (is_http_url(textStr))
        addr = strdup(textStr);
    else
        raw = read_from_path(textStr, &span);
    env->ReleaseStringUTFChars(file_path, textStr);
    if (!raw && !addr) {
        jniThrowException(env, "java/io/IOException", "setDataSource failed");
        return;
    }
    pthread_mutex_lock(&lockObj);
    release_source(n);
    n->raw = raw;
    n->raw_size = span;
    n->addr = addr;
    pthread_mutex_unlock(&lockObj);
}

typedef struct PrepareReq {
    int ident;
    unsigned epoch;
    uint8_t* raw;
    size_t span;
    char* addr;
} PrepareReq;

static int pop_prepare(Obj* n, PrepareReq* h)
{
    memset(h, 0, sizeof(*h));
    if (!n->raw && !n->addr)
        return -1;
    h->ident = n->ident;
    h->epoch = n->epoch;
    if (n->addr) {
        h->addr = strdup(n->addr);
    } else {
        h->raw = (uint8_t*) malloc(n->raw_size);
        if (!h->raw)
            return -1;
        memcpy(h->raw, n->raw, n->raw_size);
        h->span = n->raw_size;
    }
    return 0;
}

static VideoStart video_start;

extern "C" void video_renderer_set(VideoStart start)
{
    video_start = start;
}

static long long video_position(int player, unsigned generation)
{
    long long position = -1;
    pthread_mutex_lock(&lockObj);
    Obj* n = find_obj(player, KIND_PLAYER);
    if (n && n->epoch == generation)
        position = n->audio && n->payload ? (long long) audio_get_pos(n->audio) * 1000 / n->payload->sampleRate : 0;
    pthread_mutex_unlock(&lockObj);
    return position;
}

static int video_surface(JNIEnv* env, int player, unsigned generation, unsigned* serial, jobject* surface)
{
    int changed = 0;
    pthread_mutex_lock(&lockObj);
    Obj* n = find_obj(player, KIND_PLAYER);
    if (n && n->epoch == generation && n->surface_serial != *serial) {
        *serial = n->surface_serial;
        *surface = n->surface ? env->NewLocalRef(n->surface) : NULL;
        changed = 1;
    }
    pthread_mutex_unlock(&lockObj);
    return changed;
}

static const VideoSource video_source = { video_position, video_surface };

static int is_mp4(const uint8_t* data, size_t size)
{
    return data && size > 12 && !memcmp(data + 4, "ftyp", 4);
}

static AudioData* cover_video(AudioData* audio, long long duration_ms)
{
    uint32_t rate = audio ? audio->sampleRate : 8000;
    int channels = audio ? audio->channelCount : 1;
    long long needed = duration_ms * rate / 1000;
    if (needed <= 0 || needed * channels * 2 > (long long) RAW_LIMIT || (audio && (long long) audio->frame_count + rate / 10 >= needed))
        return audio;
    int16_t* samples = (int16_t*) calloc((size_t) needed * channels, 2);
    if (!samples)
        return audio;
    if (audio)
        memcpy(samples, audio->frame, (size_t) audio->frame_count * channels * 2);
    AudioData* padded = audio_data_new(samples, (uint32_t) needed, rate, channels);
    if (!padded)
        return audio;
    audio_data_release(audio);
    return padded;
}

static void find_loop(void* context, const char* name, const char* value)
{
    if (!strcmp(name, "android_loop") && !strcasecmp(value, "true"))
        *(int*) context = 1;
}

static int loop_count(const Obj* n)
{
    return n->loop || (n->auto_loop && n->stream_type != 5) ? -1 : 0;
}

static int init_engine(PrepareReq* h)
{
    int auto_loop = 0;
    if (h->raw)
        tags_parse(h->raw, h->span, find_loop, &auto_loop);
    AudioData* payload = h->addr ? audio_decode_url(h->addr) : audio_decode(h->raw, h->span);
    Video* video = video_start && is_mp4(h->raw, h->span) ? video_open(h->raw, h->span) : NULL;
    Obj* n;
    int isOk = 0;
    if (video)
        payload = cover_video(payload, video_duration_ms(video));
    free(h->raw);
    free(h->addr);
    pthread_mutex_lock(&lockObj);
    n = find_obj(h->ident, KIND_PLAYER);
    if (n && n->epoch == h->epoch && payload) {
        audio_close(n->audio);
        audio_data_release(n->payload);
        n->payload = payload;
        payload = NULL;
        n->audio = audio_open(n->stream_type);
        if (n->audio) {
            audio_set_data(n->audio, n->payload);
            n->auto_loop = auto_loop;
            audio_set_loop(n->audio, loop_count(n), 0, 0);
            audio_set_volume(n->audio, n->leftSide, n->rightSide);
            audio_set_done_cb(n->audio, on_playback_done, n->ident);
            n->ready = 1;
            isOk = 1;
            if (video && n->video_generation != n->epoch + 1) {
                n->video_generation = n->epoch + 1;
                n->video_width = video_width(video);
                n->video_height = video_height(video);
                push_event(n->ident, EVENT_VIDEO_SIZE, n->video_width, n->video_height);
                video_start(video, n->ident, n->epoch, &video_source);
                video = NULL;
            }
        }
    }
    pthread_mutex_unlock(&lockObj);
    video_close(video);
    audio_data_release(payload);
    return isOk;
}

static void player_prepare(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    PrepareReq h;
    int ident;
    if (!n || pop_prepare(n, &h)) {
        jniThrowException(env, "java/lang/IllegalStateException", NULL);
        return;
    }
    ident = h.ident;
    if (init_engine(&h))
        push_event(ident, EVENT_PREPARED, 0, 0);
    else
        jniThrowException(env, "java/io/IOException", "Prepare failed.: status=0x1");
}

static void* prepare_thread(void* payload)
{
    PrepareReq* h = (PrepareReq*) payload;
    int ident = h->ident;
    if (init_engine(h))
        push_event(ident, EVENT_PREPARED, 0, 0);
    else
        push_event(ident, EVENT_ERROR, 1, -1004);
    free(h);
    return NULL;
}

static void player_prepare_async(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    PrepareReq* h = (PrepareReq*) calloc(1, sizeof(*h));
    pthread_t thread;
    if (!n || !h || pop_prepare(n, h)) {
        free(h);
        jniThrowException(env, "java/lang/IllegalStateException", NULL);
        return;
    }
    if (pthread_create(&thread, NULL, prepare_thread, h) == 0)
        pthread_detach(thread);
    else
        prepare_thread(h);
}

static void player_start(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    if (n && n->audio)
        audio_start(n->audio);
}

static void player_pause(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    if (n && n->audio)
        audio_pause(n->audio);
}

static void player_stop(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    if (n && n->audio) {
        audio_pause(n->audio);
        audio_set_pos(n->audio, 0);
    }
}

static void player_reset(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    if (!n)
        return;
    pthread_mutex_lock(&lockObj);
    release_source(n);
    n->loop = 0;
    n->nextItem = 0;
    pthread_mutex_unlock(&lockObj);
}

static void remove_obj(JNIEnv* env, Obj* n)
{
    int i;
    pthread_mutex_lock(&lockObj);
    objs[n->ident % MAX_RECORDS] = NULL;
    if (n->kind == KIND_PLAYER) {
        release_source(n);
    } else {
        for (i = 0; i < MAX_STREAMS; i++)
            audio_close(n->streams[i].audio);
        for (i = 0; i < MAX_SAMPLES; i++)
            audio_data_release(n->sampleList[i]);
    }
    pthread_mutex_unlock(&lockObj);
    if (n->surface)
        env->DeleteGlobalRef(n->surface);
    env->DeleteGlobalRef(n->weakRef);
    free(n);
}

static void player_release(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    if (n)
        remove_obj(env, n);
    env->SetIntField(obj, player_field, 0);
}

static jboolean player_is_playing(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    return n && n->audio && audio_is_playing(n->audio);
}

static jint player_get_pos(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    return n && n->audio && n->payload ? (jint) ((int64_t) audio_get_pos(n->audio) * 1000 / n->payload->sampleRate) : 0;
}

static jint player_get_duration(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    return n && n->payload ? (jint) ((int64_t) n->payload->frame_count * 1000 / n->payload->sampleRate) : -1;
}

static void player_seek(JNIEnv* env, jobject obj, jint ms)
{
    Obj* n = mediaPlayer(env, obj);
    if (!n || !n->audio || !n->payload) {
        jniThrowException(env, "java/lang/IllegalStateException", NULL);
        return;
    }
    audio_set_pos(n->audio, (uint32_t) ((int64_t) (ms < 0 ? 0 : ms) * n->payload->sampleRate / 1000));
    push_event(n->ident, EVENT_SEEK_COMPLETE, 0, 0);
}

static void player_set_looping(JNIEnv* env, jobject obj, jboolean loop)
{
    Obj* n = mediaPlayer(env, obj);
    if (!n)
        return;
    n->loop = loop;
    if (n->audio)
        audio_set_loop(n->audio, loop_count(n), 0, 0);
}

static jboolean player_is_looping(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    return n && n->loop;
}

static void player_set_volume(JNIEnv* env, jobject obj, jfloat leftSide, jfloat rightSide)
{
    Obj* n = mediaPlayer(env, obj);
    if (!n)
        return;
    n->leftSide = leftSide;
    n->rightSide = rightSide;
    if (n->audio)
        audio_set_volume(n->audio, leftSide, rightSide);
}

static void player_set_stream_type(JNIEnv* env, jobject obj, jint kind)
{
    Obj* n = mediaPlayer(env, obj);
    if (!n)
        return;
    n->stream_type = kind;
    if (n->audio)
        audio_set_stream_type(n->audio, kind);
}

static jint player_get_session(JNIEnv* env, jobject obj)
{
    Obj* n = mediaPlayer(env, obj);
    return n ? n->session : 0;
}

static void player_set_session(JNIEnv* env, jobject obj, jint session)
{
    Obj* n = mediaPlayer(env, obj);
    if (n)
        n->session = session;
}

static void player_set_next(JNIEnv* env, jobject obj, jobject other)
{
    Obj* n = mediaPlayer(env, obj);
    if (n)
        n->nextItem = other ? env->GetIntField(other, player_field) : 0;
}

static void player_set_surface(JNIEnv* env, jobject object, jobject surface)
{
    Obj* n = mediaPlayer(env, object);
    if (!n)
        return;
    jobject global = surface ? env->NewGlobalRef(surface) : NULL;
    pthread_mutex_lock(&lockObj);
    jobject previous = n->surface;
    n->surface = global;
    n->surface_serial++;
    pthread_mutex_unlock(&lockObj);
    if (previous)
        env->DeleteGlobalRef(previous);
}

static jint player_video_width(JNIEnv* env, jobject object)
{
    Obj* n = mediaPlayer(env, object);
    return n ? n->video_width : 0;
}

static jint player_video_height(JNIEnv* env, jobject object)
{
    Obj* n = mediaPlayer(env, object);
    return n ? n->video_height : 0;
}

static jint player_zero(JNIEnv*, jobject) { return 0; }
static jint player_zero_int(JNIEnv*, jobject, jint) { return 0; }
static jint player_zero_obj(JNIEnv*, jobject, jobject) { return 0; }
static jint player_invoke(JNIEnv*, jobject, jobject, jobject) { return 0; }
static jint player_endpoint_unsupported(JNIEnv*, jobject, jstring, jint) { return -38; }
static void player_noop_float(JNIEnv*, jobject, jfloat) {}
static void player_noop_int(JNIEnv*, jobject, jint) {}
static void player_noop_obj(JNIEnv*, jobject, jobject) {}
static jboolean player_no_metadata(JNIEnv*, jobject, jboolean, jboolean, jobject) { return JNI_FALSE; }

#define Y(itemName, sig, fn) { (char*) itemName, (char*) sig, (void*) fn }

static JNINativeMethod player_methods[] = {
    Y("native_init", "()V", player_native_init),
    Y("native_setup", "(Ljava/lang/Object;)V", player_setup),
    Y("_setDataSource", "(Ljava/io/FileDescriptor;JJ)V", player_set_source_file),
    Y("_setDataSource", "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V", player_set_source_path),
    Y("_setVideoSurface", "(Landroid/view/Surface;)V", player_set_surface),
    Y("prepare", "()V", player_prepare),
    Y("prepareAsync", "()V", player_prepare_async),
    Y("_start", "()V", player_start),
    Y("_pause", "()V", player_pause),
    Y("_stop", "()V", player_stop),
    Y("_reset", "()V", player_reset),
    Y("_release", "()V", player_release),
    Y("native_finalize", "()V", player_release),
    Y("isPlaying", "()Z", player_is_playing),
    Y("getCurrentPosition", "()I", player_get_pos),
    Y("getDuration", "()I", player_get_duration),
    Y("seekTo", "(I)V", player_seek),
    Y("setLooping", "(Z)V", player_set_looping),
    Y("isLooping", "()Z", player_is_looping),
    Y("setVolume", "(FF)V", player_set_volume),
    Y("setAudioStreamType", "(I)V", player_set_stream_type),
    Y("getAudioSessionId", "()I", player_get_session),
    Y("setAudioSessionId", "(I)V", player_set_session),
    Y("setNextMediaPlayer", "(Landroid/media/MediaPlayer;)V", player_set_next),
    Y("getVideoWidth", "()I", player_video_width),
    Y("getVideoHeight", "()I", player_video_height),
    Y("attachAuxEffect", "(I)V", player_noop_int),
    Y("setAuxEffectSendLevel", "(F)V", player_noop_float),
    Y("native_getMetadata", "(ZZLandroid/os/Parcel;)Z", player_no_metadata),
    Y("native_invoke", "(Landroid/os/Parcel;Landroid/os/Parcel;)I", player_invoke),
    Y("native_setMetadataFilter", "(Landroid/os/Parcel;)I", player_zero_obj),
    Y("native_pullBatteryData", "(Landroid/os/Parcel;)I", player_zero_obj),
    Y("native_setRetransmitEndpoint", "(Ljava/lang/String;I)I", player_endpoint_unsupported),
    Y("updateProxyConfig", "(Landroid/net/ProxyProperties;)V", player_noop_obj),
};

static Obj* pool(JNIEnv* env, jobject obj)
{
    return find_obj(env->GetIntField(obj, pool_field), KIND_POOL);
}

static jint pool_setup(JNIEnv* env, jobject obj, jobject weakRef, jint maxVal, jint stream_type, jint)
{
    Obj* n = (Obj*) calloc(1, sizeof(*n));
    int ident;
    if (!n)
        return -12;
    n->kind = KIND_POOL;
    n->maxVal = maxVal < 1 ? 1 : (maxVal > MAX_STREAMS ? MAX_STREAMS : maxVal);
    n->stream_type = stream_type;
    ident = add_obj(env, n, weakRef);
    if (!ident) {
        free(n);
        return -12;
    }
    env->SetIntField(obj, pool_field, ident);
    return 0;
}

static int add_sample(Obj* n, uint8_t* raw, size_t span)
{
    AudioData* payload = raw ? audio_decode(raw, span) : NULL;
    int no = 0, i;
    free(raw);
    pthread_mutex_lock(&lockObj);
    for (i = 0; i < MAX_SAMPLES - 1; i++) {
        int candidate = 1 + (n->next_sample + i) % (MAX_SAMPLES - 1);
        if (!n->sampleList[candidate]) {
            no = candidate;
            n->next_sample = candidate;
            n->sampleList[candidate] = payload;
            break;
        }
    }
    pthread_mutex_unlock(&lockObj);
    if (!no) {
        audio_data_release(payload);
        return 0;
    }
    push_event(n->ident, EVENT_SAMPLE_LOADED, no, payload ? 0 : -1);
    return no;
}

static jint pool_load_file(JNIEnv* env, jobject obj, jobject desc, jlong startMark, jlong dataLen, jint)
{
    Obj* n = pool(env, obj);
    size_t span = 0;
    uint8_t* raw;
    if (!n)
        return 0;
    raw = read_from_file(jniGetFDFromFileDescriptor(env, desc), startMark, dataLen, &span);
    return add_sample(n, raw, span);
}

static jint pool_load_path(JNIEnv* env, jobject obj, jstring file_path, jint)
{
    Obj* n = pool(env, obj);
    size_t span = 0;
    uint8_t* raw;
    const char* textStr;
    if (!n || !file_path)
        return 0;
    textStr = env->GetStringUTFChars(file_path, NULL);
    raw = read_from_path(textStr, &span);
    env->ReleaseStringUTFChars(file_path, textStr);
    return raw ? add_sample(n, raw, span) : 0;
}

static AudioStream* find_stream(Obj* n, int ident)
{
    int i;
    for (i = 0; n && i < n->maxVal; i++) {
        if (n->streams[i].audio && n->streams[i].ident == ident)
            return &n->streams[i];
    }
    return NULL;
}

static jint pool_play(JNIEnv* env, jobject obj, jint sample, jfloat leftSide, jfloat rightSide, jint priority, jint loop, jfloat ratioValue)
{
    Obj* n = pool(env, obj);
    AudioStream* selected = NULL;
    int i, retVal = 0;
    if (!n || sample <= 0 || sample >= MAX_SAMPLES || !n->sampleList[sample])
        return 0;
    pthread_mutex_lock(&lockObj);
    for (i = 0; i < n->maxVal; i++) {
        AudioStream* a = &n->streams[i];
        if (!a->audio || (!a->paused && !audio_is_playing(a->audio))) {
            selected = a;
            break;
        }
        if (a->priority <= priority && (!selected || a->priority < selected->priority))
            selected = a;
    }
    if (selected) {
        audio_close(selected->audio);
        selected->audio = audio_open(n->stream_type);
        if (selected->audio) {
            retVal = selected->ident = ++n->next_stream;
            selected->priority = priority;
            selected->paused = 0;
            audio_set_data(selected->audio, n->sampleList[sample]);
            audio_set_loop(selected->audio, loop, 0, 0);
            audio_set_rate(selected->audio, ratioValue);
            audio_set_volume(selected->audio, leftSide, rightSide);
            audio_start(selected->audio);
        }
    }
    pthread_mutex_unlock(&lockObj);
    return retVal;
}

static void pool_pause(JNIEnv* env, jobject obj, jint ioStream)
{
    AudioStream* a = find_stream(pool(env, obj), ioStream);
    if (a && audio_is_playing(a->audio)) {
        a->paused = 1;
        audio_pause(a->audio);
    }
}

static void pool_resume(JNIEnv* env, jobject obj, jint ioStream)
{
    AudioStream* a = find_stream(pool(env, obj), ioStream);
    if (a && a->paused) {
        a->paused = 0;
        audio_start(a->audio);
    }
}

static void pool_stop(JNIEnv* env, jobject obj, jint ioStream)
{
    AudioStream* a = find_stream(pool(env, obj), ioStream);
    if (a) {
        a->paused = 0;
        audio_pause(a->audio);
    }
}

static void pool_set_volume(JNIEnv* env, jobject obj, jint ioStream, jfloat leftSide, jfloat rightSide)
{
    AudioStream* a = find_stream(pool(env, obj), ioStream);
    if (a)
        audio_set_volume(a->audio, leftSide, rightSide);
}

static void pool_set_rate(JNIEnv* env, jobject obj, jint ioStream, jfloat ratioValue)
{
    AudioStream* a = find_stream(pool(env, obj), ioStream);
    if (a)
        audio_set_rate(a->audio, ratioValue);
}

static void pool_set_loop(JNIEnv* env, jobject obj, jint ioStream, jint loop)
{
    AudioStream* a = find_stream(pool(env, obj), ioStream);
    if (a)
        audio_set_loop(a->audio, loop, 0, 0);
}

static void pool_set_priority(JNIEnv* env, jobject obj, jint ioStream, jint priority)
{
    AudioStream* a = find_stream(pool(env, obj), ioStream);
    if (a)
        a->priority = priority;
}

static void pool_set_all(JNIEnv* env, jobject obj, int resumeFlag)
{
    Obj* n = pool(env, obj);
    int i;
    for (i = 0; n && i < n->maxVal; i++) {
        AudioStream* a = &n->streams[i];
        if (!a->audio)
            continue;
        if (resumeFlag && a->paused) {
            a->paused = 0;
            audio_start(a->audio);
        } else if (!resumeFlag && audio_is_playing(a->audio)) {
            a->paused = 1;
            audio_pause(a->audio);
        }
    }
}

static void pool_auto_pause(JNIEnv* env, jobject obj) { pool_set_all(env, obj, 0); }
static void pool_auto_resume(JNIEnv* env, jobject obj) { pool_set_all(env, obj, 1); }

static jboolean pool_unload(JNIEnv* env, jobject obj, jint sample)
{
    Obj* n = pool(env, obj);
    AudioData* payload;
    if (!n || sample <= 0 || sample >= MAX_SAMPLES || !n->sampleList[sample])
        return JNI_FALSE;
    pthread_mutex_lock(&lockObj);
    payload = n->sampleList[sample];
    n->sampleList[sample] = NULL;
    pthread_mutex_unlock(&lockObj);
    audio_data_release(payload);
    return JNI_TRUE;
}

static void pool_release(JNIEnv* env, jobject obj)
{
    Obj* n = pool(env, obj);
    if (n)
        remove_obj(env, n);
    env->SetIntField(obj, pool_field, 0);
}

static JNINativeMethod pool_methods[] = {
    Y("native_setup", "(Ljava/lang/Object;III)I", pool_setup),
    Y("_load", "(Ljava/io/FileDescriptor;JJI)I", pool_load_file),
    Y("_load", "(Ljava/lang/String;I)I", pool_load_path),
    Y("play", "(IFFIIF)I", pool_play),
    Y("pause", "(I)V", pool_pause),
    Y("resume", "(I)V", pool_resume),
    Y("stop", "(I)V", pool_stop),
    Y("setVolume", "(IFF)V", pool_set_volume),
    Y("setRate", "(IF)V", pool_set_rate),
    Y("setLoop", "(II)V", pool_set_loop),
    Y("setPriority", "(II)V", pool_set_priority),
    Y("autoPause", "()V", pool_auto_pause),
    Y("autoResume", "()V", pool_auto_resume),
    Y("unload", "(I)Z", pool_unload),
    Y("release", "()V", pool_release),
};

#define PCM16 2
#define MODE_STATIC 0

typedef struct AudioTrackState {
    AudioTest* audio;
    int channelCount;
    int fmt;
    int opMode;
    uint32_t sampleRate;
    uint32_t frame_size;
    int16_t* static_pcm;
    uint32_t static_frames;
    int wasChanged;
    int session;
    int play_rate;
} AudioTrackState;

static jfieldID track_field;

static AudioTrackState* track(JNIEnv* env, jobject obj)
{
    return (AudioTrackState*) (intptr_t) env->GetIntField(obj, track_field);
}

static int popcount(unsigned int m)
{
    int n = 0;
    for (; m; m >>= 1)
        n += m & 1;
    return n;
}

static jint track_setup(JNIEnv* env, jobject obj, jobject, jint stream_type, jint sampleRate, jint mask, jint fmt, jint span,
                   jint opMode, jintArray session)
{
    AudioTrackState* z = (AudioTrackState*) calloc(1, sizeof(*z));
    int channelCount = popcount((unsigned int) mask);
    jint no;
    if (!z || channelCount < 1 || channelCount > 8 || sampleRate <= 0 || span <= 0) {
        free(z);
        return -1;
    }
    z->channelCount = channelCount;
    z->fmt = fmt;
    z->opMode = opMode;
    z->sampleRate = (uint32_t) sampleRate;
    z->play_rate = sampleRate;
    z->frame_size = (uint32_t) span / (uint32_t) (channelCount * (fmt == PCM16 ? 2 : 1));
    if (opMode == MODE_STATIC) {
        z->static_pcm = (int16_t*) calloc(z->frame_size ? z->frame_size : 1, (size_t) channelCount * 2);
        z->audio = audio_open(stream_type);
    } else {
        z->audio = audio_open_stream(stream_type, z->sampleRate, channelCount, z->frame_size);
    }
    if (!z->audio || (opMode == MODE_STATIC && !z->static_pcm)) {
        audio_close(z->audio);
        free(z->static_pcm);
        free(z);
        return -1;
    }
    no = __sync_add_and_fetch(&last_session, 1);
    if (session)
        env->SetIntArrayRegion(session, 0, 1, &no);
    z->session = no;
    env->SetIntField(obj, track_field, (jint) (intptr_t) z);
    return 0;
}

static void track_release(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    if (!z)
        return;
    env->SetIntField(obj, track_field, 0);
    audio_close(z->audio);
    free(z->static_pcm);
    free(z);
}

static uint32_t track_write_frames(AudioTrackState* z, const int16_t* frame, uint32_t elemCount)
{
    if (z->opMode != MODE_STATIC)
        return audio_write(z->audio, frame, elemCount);
    if (elemCount > z->frame_size)
        elemCount = z->frame_size;
    memcpy(z->static_pcm, frame, (size_t) elemCount * z->channelCount * 2);
    z->static_frames = elemCount;
    z->wasChanged = 1;
    return elemCount;
}

static jint track_write_byte(JNIEnv* env, jobject obj, jbyteArray payload, jint startMark, jint span, jint fmt)
{
    AudioTrackState* z = track(env, obj);
    int sample_size = fmt == PCM16 ? 2 : 1;
    int16_t* frame;
    jbyte* raw;
    uint32_t elemCount, i;
    if (!z || !payload || startMark < 0 || span < 0 || startMark + span > env->GetArrayLength(payload))
        return -2;
    elemCount = (uint32_t) span / (uint32_t) (sample_size * z->channelCount);
    frame = (int16_t*) malloc((size_t) (elemCount ? elemCount : 1) * z->channelCount * 2);
    raw = (jbyte*) malloc((size_t) (span ? span : 1));
    if (!frame || !raw) {
        free(frame);
        free(raw);
        return -1;
    }
    env->GetByteArrayRegion(payload, startMark, span, raw);
    if (fmt == PCM16) {
        memcpy(frame, raw, (size_t) elemCount * z->channelCount * 2);
    } else {
        for (i = 0; i < elemCount * z->channelCount; i++)
            frame[i] = (int16_t) (((uint8_t) raw[i] - 128) << 8);
    }
    elemCount = track_write_frames(z, frame, elemCount);
    free(frame);
    free(raw);
    return (jint) (elemCount * sample_size * z->channelCount);
}

static jint track_write_short(JNIEnv* env, jobject obj, jshortArray payload, jint startMark, jint span, jint)
{
    AudioTrackState* z = track(env, obj);
    int16_t* frame;
    uint32_t elemCount;
    if (!z || !payload || startMark < 0 || span < 0 || startMark + span > env->GetArrayLength(payload))
        return -2;
    elemCount = (uint32_t) span / (uint32_t) z->channelCount;
    frame = (int16_t*) malloc((size_t) (elemCount ? elemCount : 1) * z->channelCount * 2);
    if (!frame)
        return -1;
    env->GetShortArrayRegion(payload, startMark, (jsize) (elemCount * z->channelCount), frame);
    elemCount = track_write_frames(z, frame, elemCount);
    free(frame);
    return (jint) (elemCount * z->channelCount);
}

static void track_start(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    if (!z)
        return;
    if (z->opMode == MODE_STATIC && z->wasChanged) {
        size_t rawBytes = (size_t) z->static_frames * z->channelCount * 2;
        int16_t* copyBuf = (int16_t*) malloc(rawBytes ? rawBytes : 1);
        AudioData* v;
        if (!copyBuf)
            return;
        memcpy(copyBuf, z->static_pcm, rawBytes);
        v = audio_data_new(copyBuf, z->static_frames, z->sampleRate, z->channelCount);
        if (!v)
            return;
        audio_set_data(z->audio, v);
        audio_data_release(v);
        z->wasChanged = 0;
    }
    audio_start(z->audio);
}

static void track_stop(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    if (z)
        audio_stop(z->audio);
}

static void track_pause(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    if (z)
        audio_pause(z->audio);
}

static void track_flush(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    if (z && z->opMode != MODE_STATIC)
        audio_flush(z->audio);
}

static void track_set_volume(JNIEnv* env, jobject obj, jfloat leftSide, jfloat rightSide)
{
    AudioTrackState* z = track(env, obj);
    if (z)
        audio_set_volume(z->audio, leftSide, rightSide);
}

static jint track_set_rate(JNIEnv* env, jobject obj, jint sampleRate)
{
    AudioTrackState* z = track(env, obj);
    if (!z || sampleRate <= 0)
        return -2;
    z->play_rate = sampleRate;
    audio_set_rate(z->audio, (float) sampleRate / (float) z->sampleRate);
    return 0;
}

static jint track_get_rate(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    return z ? z->play_rate : 0;
}

static jint track_get_pos(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    return z ? (jint) audio_get_pos(z->audio) : 0;
}

static jint track_set_pos(JNIEnv* env, jobject obj, jint frame)
{
    AudioTrackState* z = track(env, obj);
    if (!z || frame < 0)
        return -2;
    audio_set_pos(z->audio, (uint32_t) frame);
    return 0;
}

static jint track_set_loop(JNIEnv* env, jobject obj, jint head, jint endPos, jint itemCount)
{
    AudioTrackState* z = track(env, obj);
    if (!z || head < 0 || endPos < 0)
        return -2;
    audio_set_loop(z->audio, itemCount, (uint32_t) head, (uint32_t) endPos);
    return 0;
}

static jint track_reload(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    if (z)
        audio_set_pos(z->audio, 0);
    return 0;
}

static jint track_min_buf_size(JNIEnv*, jclass, jint sampleRate, jint channelCount, jint fmt)
{
    return sampleRate / 10 * channelCount * (fmt == PCM16 ? 2 : 1);
}

static jint track_output_rate(JNIEnv*, jclass, jint) { return 44100; }

static jint track_frame_count(JNIEnv* env, jobject obj)
{
    AudioTrackState* z = track(env, obj);
    return z ? (jint) z->frame_size : 0;
}

static jint track_latency(JNIEnv*, jobject) { return 93; }
static jint track_zero(JNIEnv*, jobject) { return 0; }
static jint track_zero_int(JNIEnv*, jobject, jint) { return 0; }
static jint track_zero_float(JNIEnv*, jobject, jfloat) { return 0; }
static jint track_no_timestamp(JNIEnv*, jobject, jlongArray) { return -1; }
static void track_noop_float(JNIEnv*, jobject, jfloat) {}

static JNINativeMethod track_methods[] = {
    Y("native_setup", "(Ljava/lang/Object;IIIIII[I)I", track_setup),
    Y("native_release", "()V", track_release),
    Y("native_finalize", "()V", track_release),
    Y("native_write_byte", "([BIII)I", track_write_byte),
    Y("native_write_short", "([SIII)I", track_write_short),
    Y("native_start", "()V", track_start),
    Y("native_stop", "()V", track_stop),
    Y("native_pause", "()V", track_pause),
    Y("native_flush", "()V", track_flush),
    Y("native_setVolume", "(FF)V", track_set_volume),
    Y("native_set_playback_rate", "(I)I", track_set_rate),
    Y("native_get_playback_rate", "()I", track_get_rate),
    Y("native_get_position", "()I", track_get_pos),
    Y("native_set_position", "(I)I", track_set_pos),
    Y("native_set_loop", "(III)I", track_set_loop),
    Y("native_reload_static", "()I", track_reload),
    Y("native_get_min_buff_size", "(III)I", track_min_buf_size),
    Y("native_get_output_sample_rate", "(I)I", track_output_rate),
    Y("native_get_native_frame_count", "()I", track_frame_count),
    Y("native_get_latency", "()I", track_latency),
    Y("native_get_marker_pos", "()I", track_zero),
    Y("native_set_marker_pos", "(I)I", track_zero_int),
    Y("native_get_pos_update_period", "()I", track_zero),
    Y("native_set_pos_update_period", "(I)I", track_zero_int),
    Y("native_attachAuxEffect", "(I)I", track_zero_int),
    Y("native_setAuxEffectSendLevel", "(F)V", track_noop_float),
    Y("native_get_timestamp", "([J)I", track_no_timestamp),
};

static int volume_index[16];

static jint sys_init_stream_volume(JNIEnv*, jclass, jint kind, jint, jint maxVal)
{
    audio_init_stream_volume(kind, maxVal);
    return 0;
}

static jint sys_set_stream_volume(JNIEnv*, jclass, jint kind, jint idx, jint)
{
    if (kind >= 0 && kind < 16)
        volume_index[kind] = idx;
    audio_set_stream_volume(kind, idx);
    return 0;
}

static jint sys_get_stream_volume(JNIEnv*, jclass, jint kind, jint)
{
    return kind >= 0 && kind < 16 ? volume_index[kind] : 0;
}

static jint sys_set_master_volume(JNIEnv*, jclass, jfloat volume)
{
    audio_set_master_volume((int) (volume * 1000));
    return 0;
}

static jint sys_set_master_mute(JNIEnv*, jclass, jboolean muted)
{
    audio_set_master_mute(muted);
    return 0;
}

static jint sys_sample_rate(JNIEnv*, jclass) { return 44100; }
static jint sys_frame_count(JNIEnv*, jclass) { return 1024; }
static jint sys_output_latency(JNIEnv*, jclass, jint) { return 93; }
static jint sys_device_state(JNIEnv*, jclass, jint) { return 2; }

static JNINativeMethod sys_audio_methods[] = {
    Y("initStreamVolume", "(III)I", sys_init_stream_volume),
    Y("setStreamVolumeIndex", "(III)I", sys_set_stream_volume),
    Y("getStreamVolumeIndex", "(II)I", sys_get_stream_volume),
    Y("setMasterVolume", "(F)I", sys_set_master_volume),
    Y("setMasterMute", "(Z)I", sys_set_master_mute),
    Y("getPrimaryOutputSamplingRate", "()I", sys_sample_rate),
    Y("getPrimaryOutputFrameCount", "()I", sys_frame_count),
    Y("getOutputLatency", "(I)I", sys_output_latency),
    Y("getDevicesForStream", "(I)I", sys_device_state),
};

typedef struct ToneGen {
    AudioTest* audio;
    int stream_type;
    int volume;
} ToneGen;

static jfieldID tone_field;

static ToneGen* ton(JNIEnv* env, jobject obj)
{
    return (ToneGen*) (intptr_t) env->GetIntField(obj, tone_field);
}

static void tone_setup(JNIEnv* env, jobject obj, jint stream_type, jint volume)
{
    ToneGen* t = (ToneGen*) calloc(1, sizeof(*t));
    if (!t)
        return;
    t->stream_type = stream_type;
    t->volume = volume < 0 ? 0 : (volume > 100 ? 100 : volume);
    env->SetIntField(obj, tone_field, (jint) (intptr_t) t);
}

static jboolean tone_start(JNIEnv* env, jobject obj, jint kind, jint sure)
{
    static const int line[] = { 941, 697, 697, 697, 770, 770, 770, 852, 852, 852, 941, 941, 697, 770, 852, 941 };
    static const int col[] = { 1336, 1209, 1336, 1477, 1209, 1336, 1477, 1209, 1336, 1477, 1209, 1477, 1633, 1633, 1633, 1633 };
    ToneGen* t = ton(env, obj);
    double f1 = 1000, f2 = 1000, gain;
    uint32_t elemCount, i;
    int16_t* frame;
    AudioData* v;
    if (!t)
        return JNI_FALSE;
    if (kind >= 0 && kind < 16) {
        f1 = line[kind];
        f2 = col[kind];
    }
    if (sure <= 0 || sure > 5000)
        sure = kind < 16 ? 3000 : 200;
    elemCount = (uint32_t) sure * 8;
    frame = (int16_t*) malloc((size_t) elemCount * 2);
    if (!frame)
        return JNI_FALSE;
    gain = 12000.0 * t->volume / 100.0;
    for (i = 0; i < elemCount; i++) {
        double z = (double) i / 8000.0;
        double envelope = i < 40 ? i / 40.0 : (elemCount - i < 40 ? (elemCount - i) / 40.0 : 1.0);
        frame[i] = (int16_t) ((sin(2 * M_PI * f1 * z) + sin(2 * M_PI * f2 * z)) * gain * envelope);
    }
    v = audio_data_new(frame, elemCount, 8000, 1);
    if (!v)
        return JNI_FALSE;
    audio_close(t->audio);
    t->audio = audio_open(t->stream_type);
    if (t->audio) {
        audio_set_data(t->audio, v);
        audio_start(t->audio);
    }
    audio_data_release(v);
    return t->audio != NULL;
}

static void tone_stop(JNIEnv* env, jobject obj)
{
    ToneGen* t = ton(env, obj);
    if (t && t->audio)
        audio_pause(t->audio);
}

static void tone_release(JNIEnv* env, jobject obj)
{
    ToneGen* t = ton(env, obj);
    if (!t)
        return;
    env->SetIntField(obj, tone_field, 0);
    audio_close(t->audio);
    free(t);
}

static jint tone_session(JNIEnv*, jobject) { return 1; }

static JNINativeMethod tone_methods[] = {
    Y("native_setup", "(II)V", tone_setup),
    Y("startTone", "(II)Z", tone_start),
    Y("stopTone", "()V", tone_stop),
    Y("release", "()V", tone_release),
    Y("native_finalize", "()V", tone_release),
    Y("getAudioSessionId", "()I", tone_session),
};

static jmethodID scan_method;

static void scan_dir(JNIEnv* env, const char* file_path, jobject receiver, int hidden, int depth)
{
    DIR* dirPath;
    struct dirent* entry;
    char fullBuf[1024];
    if (depth > 16)
        return;
    snprintf(fullBuf, sizeof(fullBuf), "%s/.nomedia", file_path);
    if (!access(fullBuf, F_OK))
        hidden = 1;
    dirPath = opendir(file_path);
    if (!dirPath)
        return;
    while ((entry = readdir(dirPath)) != NULL) {
        struct stat info;
        jstring textStr;
        int is_dir_entry;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        snprintf(fullBuf, sizeof(fullBuf), "%s%s%s", file_path, file_path[strlen(file_path) - 1] == '/' ? "" : "/", entry->d_name);
        if (stat(fullBuf, &info))
            continue;
        is_dir_entry = S_ISDIR(info.st_mode);
        if (!is_dir_entry && !S_ISREG(info.st_mode))
            continue;
        textStr = env->NewStringUTF(fullBuf);
        if (!textStr) {
            env->ExceptionClear();
            continue;
        }
        env->CallVoidMethod(receiver, scan_method, textStr, (jlong) info.st_mtime, (jlong) (is_dir_entry ? 0 : info.st_size),
                            (jboolean) is_dir_entry, (jboolean) (hidden || entry->d_name[0] == '.'));
        env->DeleteLocalRef(textStr);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            break;
        }
        if (is_dir_entry)
            scan_dir(env, fullBuf, receiver, hidden || entry->d_name[0] == '.', depth + 1);
    }
    closedir(dirPath);
}

static void scanner_dir(JNIEnv* env, jobject, jstring file_path, jobject receiver)
{
    const char* textStr;
    if (!file_path || !receiver)
        return;
    textStr = env->GetStringUTFChars(file_path, NULL);
    scan_dir(env, textStr, receiver, 0, 0);
    env->ReleaseStringUTFChars(file_path, textStr);
}

static void scanner_noop(JNIEnv*, jobject) {}
static void scanner_init(JNIEnv* env, jclass)
{
    jclass receiver = env->FindClass("android/media/MediaScannerClient");
    if (receiver)
        scan_method = env->GetMethodID(receiver, "scanFile", "(Ljava/lang/String;JJZZ)V");
}
typedef struct TagTarget {
    JNIEnv* env;
    jobject client;
    jmethodID method;
} TagTarget;

static jstring utf8_to_java(JNIEnv* env, const char* text)
{
    jchar wide[1024];
    const uint8_t* p = (const uint8_t*) text;
    int n = 0;
    while (*p && n < 1022) {
        uint32_t c = *p++;
        int extra = c >= 0xf0 ? 3 : (c >= 0xe0 ? 2 : (c >= 0xc0 ? 1 : 0));
        if (extra)
            c &= 0x3f >> extra;
        while (extra-- && (*p & 0xc0) == 0x80)
            c = (c << 6) | (*p++ & 0x3f);
        if (c >= 0x10000) {
            wide[n++] = (jchar) (0xd800 + ((c - 0x10000) >> 10));
            c = 0xdc00 + ((c - 0x10000) & 0x3ff);
        }
        wide[n++] = (jchar) c;
    }
    return env->NewString(wide, n);
}

static void send_tag(void* context, const char* name, const char* value)
{
    TagTarget* target = (TagTarget*) context;
    JNIEnv* env = target->env;
    jstring key, text;
    if (env->ExceptionCheck())
        return;
    key = utf8_to_java(env, name);
    text = utf8_to_java(env, value);
    if (key && text)
        env->CallVoidMethod(target->client, target->method, key, text);
    env->DeleteLocalRef(key);
    env->DeleteLocalRef(text);
}

static void scanner_file(JNIEnv* env, jobject, jstring file_path, jstring, jobject receiver)
{
    const char* textStr;
    uint8_t* payload;
    size_t span = 0;
    TagTarget target;
    jclass type;
    if (!file_path || !receiver)
        return;
    type = env->GetObjectClass(receiver);
    target.env = env;
    target.client = receiver;
    target.method = env->GetMethodID(type, "handleStringTag", "(Ljava/lang/String;Ljava/lang/String;)V");
    env->DeleteLocalRef(type);
    if (!target.method) {
        env->ExceptionClear();
        return;
    }
    textStr = env->GetStringUTFChars(file_path, NULL);
    payload = read_from_path(textStr, &span);
    env->ReleaseStringUTFChars(file_path, textStr);
    if (!payload)
        return;
    tags_parse(payload, span, send_tag, &target);
    free(payload);
}
static void scanner_native(JNIEnv*, jobject, jstring) {}
static jbyteArray scanner_album_art(JNIEnv*, jobject, jobject) { return NULL; }

static JNINativeMethod scanner_methods[] = {
    Y("native_init", "()V", scanner_init),
    Y("native_setup", "()V", scanner_noop),
    Y("native_finalize", "()V", scanner_noop),
    Y("processDirectory", "(Ljava/lang/String;Landroid/media/MediaScannerClient;)V", scanner_dir),
    Y("processFile", "(Ljava/lang/String;Ljava/lang/String;Landroid/media/MediaScannerClient;)V", scanner_file),
    Y("setLocale", "(Ljava/lang/String;)V", scanner_native),
    Y("extractAlbumArt", "(Ljava/io/FileDescriptor;)[B", scanner_album_art),
};

typedef struct Retriever {
    uint8_t* data;
    size_t size;
} Retriever;

static jfieldID retriever_field;

static Retriever* retriever(JNIEnv* env, jobject object)
{
    return (Retriever*) (intptr_t) env->GetIntField(object, retriever_field);
}

static void retriever_init(JNIEnv* env, jclass type)
{
    retriever_field = env->GetFieldID(type, "mNativeContext", "I");
}

static void retriever_setup(JNIEnv* env, jobject object)
{
    env->SetIntField(object, retriever_field, (jint) (intptr_t) calloc(1, sizeof(Retriever)));
}

static void retriever_release(JNIEnv* env, jobject object)
{
    Retriever* r = retriever(env, object);
    if (!r)
        return;
    env->SetIntField(object, retriever_field, 0);
    free(r->data);
    free(r);
}

static void retriever_store(JNIEnv* env, Retriever* r, uint8_t* data, size_t size)
{
    if (!data) {
        jniThrowException(env, "java/lang/RuntimeException", "setDataSource failed");
        return;
    }
    free(r->data);
    r->data = data;
    r->size = size;
}

static void retriever_path(JNIEnv* env, jobject object, jstring path, jobjectArray, jobjectArray)
{
    Retriever* r = retriever(env, object);
    if (!r || !path) {
        jniThrowException(env, "java/lang/IllegalArgumentException", NULL);
        return;
    }
    const char* text = env->GetStringUTFChars(path, NULL);
    size_t size = 0;
    uint8_t* data = read_from_path(text, &size);
    env->ReleaseStringUTFChars(path, text);
    retriever_store(env, r, data, size);
}

static void retriever_descriptor(JNIEnv* env, jobject object, jobject descriptor, jlong offset, jlong length)
{
    Retriever* r = retriever(env, object);
    if (!r || !descriptor) {
        jniThrowException(env, "java/lang/IllegalArgumentException", NULL);
        return;
    }
    size_t size = 0;
    uint8_t* data = read_from_file(jniGetFDFromFileDescriptor(env, descriptor), offset, length, &size);
    retriever_store(env, r, data, size);
}

static jobject bitmap_of(JNIEnv* env, const uint32_t* pixels, int width, int height)
{
    jintArray colors = env->NewIntArray(width * height);
    if (!colors)
        return NULL;
    jint* target = env->GetIntArrayElements(colors, NULL);
    for (int i = 0; target && i < width * height; i++) {
        uint32_t p = pixels[i];
        target[i] = (jint) (0xff000000u | ((p & 0xffu) << 16) | (p & 0xff00u) | ((p >> 16) & 0xffu));
    }
    if (target)
        env->ReleaseIntArrayElements(colors, target, 0);
    jclass config = env->FindClass("android/graphics/Bitmap$Config");
    jclass bitmap = env->FindClass("android/graphics/Bitmap");
    if (!config || !bitmap)
        return NULL;
    jobject format = env->GetStaticObjectField(config, env->GetStaticFieldID(config, "ARGB_8888", "Landroid/graphics/Bitmap$Config;"));
    jmethodID create = env->GetStaticMethodID(bitmap, "createBitmap", "([IIILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;");
    return create ? env->CallStaticObjectMethod(bitmap, create, colors, width, height, format) : NULL;
}

static jobject retriever_frame(JNIEnv* env, jobject object, jlong time_us, jint)
{
    Retriever* r = retriever(env, object);
    Video* video = r && is_mp4(r->data, r->size) ? video_open(r->data, r->size) : NULL;
    if (!video)
        return NULL;
    long long wanted = time_us >= 0 ? time_us / 1000 : (video_duration_ms(video) > 2000 ? 1000 : 0);
    long long time = 0;
    if (wanted > 0)
        video_seek(video, wanted);
    int found = video_next(video, &time);
    for (int i = 0; found && time < wanted && i < 600; i++) {
        if (!video_next(video, &time))
            break;
    }
    jobject result = found ? bitmap_of(env, video_pixels(video), video_width(video), video_height(video)) : NULL;
    video_close(video);
    return result;
}

typedef struct TagSearch {
    const char* name;
    char value[512];
    int found;
} TagSearch;

static void find_tag(void* context, const char* name, const char* value)
{
    TagSearch* search = (TagSearch*) context;
    if (!search->found && !strcmp(search->name, name)) {
        strncpy(search->value, value, sizeof(search->value) - 1);
        search->found = 1;
    }
}

static jstring retriever_metadata(JNIEnv* env, jobject object, jint key)
{
    static const char* const names[] = {
        NULL, "album", "artist", "author", "composer", "date", "genre", "title", "year", "duration"
    };
    Retriever* r = retriever(env, object);
    if (!r || !r->data)
        return NULL;
    if (key >= 1 && key <= 9) {
        TagSearch search;
        memset(&search, 0, sizeof(search));
        search.name = names[key];
        tags_parse(r->data, r->size, find_tag, &search);
        return search.found ? utf8_to_java(env, search.value) : NULL;
    }
    if (key == 12)
        return env->NewStringUTF(is_mp4(r->data, r->size) ? "video/mp4" : "audio/mpeg");
    if (key < 16 || key > 19 || !is_mp4(r->data, r->size))
        return NULL;
    Video* video = video_open(r->data, r->size);
    if (!video)
        return NULL;
    char text[16];
    if (key == 16 || key == 17)
        strcpy(text, "yes");
    else
        snprintf(text, sizeof(text), "%d", key == 18 ? video_width(video) : video_height(video));
    video_close(video);
    return env->NewStringUTF(text);
}

static jbyteArray retriever_picture(JNIEnv*, jobject, jint) { return NULL; }

static JNINativeMethod retriever_methods[] = {
    Y("native_init", "()V", retriever_init),
    Y("native_setup", "()V", retriever_setup),
    Y("native_finalize", "()V", retriever_release),
    Y("release", "()V", retriever_release),
    Y("_setDataSource", "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V", retriever_path),
    Y("setDataSource", "(Ljava/io/FileDescriptor;JJ)V", retriever_descriptor),
    Y("_getFrameAtTime", "(JI)Landroid/graphics/Bitmap;", retriever_frame),
    Y("extractMetadata", "(I)Ljava/lang/String;", retriever_metadata),
    Y("getEmbeddedPicture", "(I)[B", retriever_picture),
};

#define ARRAY_LEN(arr) ((int) (sizeof(arr) / sizeof(arr[0])))

static int registerSession(JNIEnv* env, const char* itemName, JNINativeMethod* methods, int itemCount)
{
    jclass clsRef = env->FindClass(itemName);
    int retVal;
    if (!clsRef) {
        env->ExceptionClear();
        return -1;
    }
    retVal = env->RegisterNatives(clsRef, methods, itemCount);
    if (retVal < 0)
        env->ExceptionClear();
    env->DeleteLocalRef(clsRef);
    return retVal;
}

extern "C" int compat_audio_register(JNIEnv* env)
{
    if (!registerSession(env, "android/media/AudioTrack", track_methods, ARRAY_LEN(track_methods))) {
        jclass clsRef = env->FindClass("android/media/AudioTrack");
        track_field = clsRef ? env->GetFieldID(clsRef, "mNativeTrackInJavaObj", "I") : NULL;
    }
    env->ExceptionClear();
    if (!registerSession(env, "android/media/ToneGenerator", tone_methods, ARRAY_LEN(tone_methods))) {
        jclass clsRef = env->FindClass("android/media/ToneGenerator");
        tone_field = clsRef ? env->GetFieldID(clsRef, "mNativeContext", "I") : NULL;
    }
    env->ExceptionClear();
    return registerSession(env, "android/media/AudioSystem", sys_audio_methods, ARRAY_LEN(sys_audio_methods));
}

extern "C" int compat_media_register(JNIEnv* env)
{
    registerSession(env, "android/media/MediaScanner", scanner_methods, ARRAY_LEN(scanner_methods));
    registerSession(env, "android/media/MediaMetadataRetriever", retriever_methods, ARRAY_LEN(retriever_methods));
    return registerSession(env, "android/media/MediaPlayer", player_methods, ARRAY_LEN(player_methods));
}

extern "C" int compat_pool_register(JNIEnv* env)
{
    jclass clsRef;
    if (registerSession(env, "android/media/SoundPool$SoundPoolImpl", pool_methods, ARRAY_LEN(pool_methods)))
        return -1;
    clsRef = env->FindClass("android/media/SoundPool$SoundPoolImpl");
    if (!clsRef)
        return -1;
    pool_class = (jclass) env->NewGlobalRef(clsRef);
    pool_field = env->GetFieldID(clsRef, "mNativeContext", "I");
    pool_post_event = env->GetStaticMethodID(clsRef, "postEventFromNative", "(Ljava/lang/Object;IIILjava/lang/Object;)V");
    if (!pool_field || !pool_post_event) {
        env->ExceptionClear();
        return -1;
    }
    return 0;
}
