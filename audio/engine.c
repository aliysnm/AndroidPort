#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "engine.h"

#define OUTPUT_SAMPLE_RATE 44100
#define CHUNK_FRAMES 1024
#define STREAM_TYPE_COUNT 12

typedef struct {
    int format;
    uint32_t rate;
    uint8_t channels;
} PaSampleSpec;

typedef void *(*PaSimpleNewFn)(const char *, const char *, int, const char *, const char *, const PaSampleSpec *, const void *, const void *, int *);
typedef int (*PaSimpleWriteFn)(void *, const void *, size_t, int *);
typedef void (*PaSimpleFreeFn)(void *);

struct AudioTest {
    AudioTest *nextItem;
    AudioData *payload;
    int16_t *ring;
    uint32_t ring_size;
    uint32_t ring_head;
    uint32_t ring_used;
    uint64_t pos;
    uint32_t played_frames;
    uint32_t sampleRate;
    int channelCount;
    int ioStream;
    int playing;
    int draining;
    int loop;
    uint32_t loop_start;
    uint32_t loop_end;
    float leftSide;
    float rightSide;
    float ratioValue;
    int kind;
    AudioDoneFn done;
    int ident;
};

typedef struct VolumeLevels {
    int32_t maxVal[STREAM_TYPE_COUNT];
    int32_t idx[STREAM_TYPE_COUNT];
    int32_t configured[STREAM_TYPE_COUNT];
    int32_t master_muted;
    int32_t muted;
} VolumeLevels;

static pthread_mutex_t lockObj = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t space_cond = PTHREAD_COND_INITIALIZER;
static AudioTest *audio_list;
static VolumeLevels *volumes;
static pthread_once_t init_once = PTHREAD_ONCE_INIT;
static int mixer_running;
static int record_fd = -1;

static void init_engine(void)
{
    static VolumeLevels local;
    int fd = shm_open("/androidport-audio", O_CREAT | O_RDWR, 0600);
    if (fd >= 0) {
        if (ftruncate(fd, (off_t) sizeof(VolumeLevels)) == 0) {
            void *p = mmap(NULL, sizeof(VolumeLevels), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED)
                volumes = (VolumeLevels *) p;
        }
        close(fd);
    }
    if (!volumes)
        volumes = &local;
}

static void ctor(void)
{
    pthread_once(&init_once, init_engine);
}

static float stream_gain(int kind)
{
    float ratioValue = 1.0f;
    if (kind < 0 || kind >= STREAM_TYPE_COUNT)
        kind = 3;
    if (volumes->muted)
        return 0.0f;
    if (volumes->configured[kind] && volumes->maxVal[kind] > 0) {
        ratioValue = (float) volumes->idx[kind] / (float) volumes->maxVal[kind];
        ratioValue *= ratioValue;
    }
    return ratioValue * (float) (1000 - volumes->master_muted) / 1000.0f;
}

AudioData *audio_data_new(int16_t *frame, uint32_t frame_count, uint32_t sampleRate, int channelCount)
{
    AudioData *v = (AudioData *) calloc(1, sizeof(*v));
    if (!v) {
        free(frame);
        return NULL;
    }
    v->frame = frame;
    v->frame_count = frame_count;
    v->sampleRate = sampleRate;
    v->channelCount = channelCount;
    v->refCount = 1;
    return v;
}

void audio_data_retain(AudioData *v)
{
    __atomic_add_fetch(&v->refCount, 1, __ATOMIC_RELAXED);
}

void audio_data_release(AudioData *v)
{
    if (v && __atomic_sub_fetch(&v->refCount, 1, __ATOMIC_ACQ_REL) == 0) {
        free(v->frame);
        free(v);
    }
}

static int has_active(void)
{
    AudioTest *s;
    for (s = audio_list; s; s = s->nextItem) {
        if (s->playing && (s->ioStream ? s->ring_used > 0 || s->draining : s->payload != NULL))
            return 1;
    }
    return 0;
}

static void read_frame(const int16_t *frame, int channelCount, uint32_t i, uint32_t next, uint32_t fraction, float *leftSide, float *rightSide)
{
    float weight = (float) fraction * (1.0f / 4294967296.0f);
    int right = channelCount == 1 ? 0 : 1;
    float left0 = (float) frame[i * channelCount], right0 = (float) frame[i * channelCount + right];
    *leftSide = left0 + ((float) frame[next * channelCount] - left0) * weight;
    *rightSide = right0 + ((float) frame[next * channelCount + right] - right0) * weight;
}

static void mix_from_buf(AudioTest *s, int32_t *total, uint32_t elemCount, float gain)
{
    AudioData *v = s->payload;
    uint64_t step = (uint64_t) ((double) v->sampleRate * s->ratioValue / OUTPUT_SAMPLE_RATE * 4294967296.0);
    uint32_t endPos = s->loop && s->loop_end && s->loop_end <= v->frame_count ? s->loop_end : v->frame_count;
    uint32_t i;
    for (i = 0; i < elemCount; i++) {
        uint32_t n = (uint32_t) (s->pos >> 32);
        float leftSide, rightSide;
        if (n >= endPos) {
            if (s->loop && endPos > s->loop_start) {
                if (s->loop > 0)
                    s->loop--;
                s->pos = (uint64_t) s->loop_start << 32;
                n = s->loop_start;
            } else {
                s->playing = 0;
                s->pos = (uint64_t) v->frame_count << 32;
                if (s->done)
                    s->done(s->ident);
                return;
            }
        }
        read_frame(v->frame, v->channelCount, n, n + 1 < endPos ? n + 1 : (s->loop && endPos > s->loop_start ? s->loop_start : n),
                   (uint32_t) s->pos, &leftSide, &rightSide);
        total[2 * i] += (int32_t) (leftSide * s->leftSide * gain);
        total[2 * i + 1] += (int32_t) (rightSide * s->rightSide * gain);
        s->pos += step;
    }
}

static void mix_from_stream(AudioTest *s, int32_t *total, uint32_t elemCount, float gain)
{
    uint64_t step = (uint64_t) ((double) s->sampleRate * s->ratioValue / OUTPUT_SAMPLE_RATE * 4294967296.0);
    uint32_t i;
    for (i = 0; i < elemCount && s->ring_used; i++) {
        float leftSide, rightSide;
        uint32_t setProgress;
        read_frame(s->ring, s->channelCount, s->ring_head, s->ring_used > 1 ? (s->ring_head + 1) % s->ring_size : s->ring_head,
                   (uint32_t) s->pos, &leftSide, &rightSide);
        total[2 * i] += (int32_t) (leftSide * s->leftSide * gain);
        total[2 * i + 1] += (int32_t) (rightSide * s->rightSide * gain);
        s->pos += step;
        setProgress = (uint32_t) (s->pos >> 32);
        s->pos &= 0xffffffffu;
        if (setProgress > s->ring_used)
            setProgress = s->ring_used;
        s->ring_head = (s->ring_head + setProgress) % s->ring_size;
        s->ring_used -= setProgress;
        s->played_frames += setProgress;
    }
    if (!s->ring_used && s->draining) {
        s->draining = 0;
        s->playing = 0;
    }
}

static void mix_audio(int16_t *output)
{
    static int32_t total[CHUNK_FRAMES * 2];
    AudioTest *s;
    int i;
    memset(total, 0, sizeof(total));
    pthread_mutex_lock(&lockObj);
    for (s = audio_list; s; s = s->nextItem) {
        if (!s->playing)
            continue;
        if (s->ioStream)
            mix_from_stream(s, total, CHUNK_FRAMES, stream_gain(s->kind));
        else if (s->payload)
            mix_from_buf(s, total, CHUNK_FRAMES, stream_gain(s->kind));
    }
    pthread_mutex_unlock(&lockObj);
    pthread_cond_broadcast(&space_cond);
    for (i = 0; i < CHUNK_FRAMES * 2; i++)
        output[i] = (int16_t) (total[i] > 32767 ? 32767 : (total[i] < -32768 ? -32768 : total[i]));
    if (record_fd >= 0)
        (void) write(record_fd, output, CHUNK_FRAMES * 2 * sizeof(int16_t));
}

static void *mixer_thread(void *payload)
{
    static int16_t pcm[CHUNK_FRAMES * 2];
    void *pa_lib = dlopen("libpulse-simple.so.0", RTLD_LAZY);
    PaSimpleNewFn pa_new = pa_lib ? (PaSimpleNewFn) dlsym(pa_lib, "pa_simple_new") : NULL;
    PaSimpleWriteFn pa_write = pa_lib ? (PaSimpleWriteFn) dlsym(pa_lib, "pa_simple_write") : NULL;
    PaSimpleFreeFn pa_free = pa_lib ? (PaSimpleFreeFn) dlsym(pa_lib, "pa_simple_free") : NULL;
    void *pa = NULL;
    const char *rec = getenv("COMPAT_AUDIO_RECORD");
    (void) payload;
    if (rec && *rec)
        record_fd = open(rec, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    for (;;) {
        pthread_mutex_lock(&lockObj);
        while (!has_active()) {
            if (pa) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += 60;
                if (pthread_cond_timedwait(&work_cond, &lockObj, &ts) == ETIMEDOUT && !has_active()) {
                    pthread_mutex_unlock(&lockObj);
                    pa_free(pa);
                    pa = NULL;
                    pthread_mutex_lock(&lockObj);
                }
            } else {
                pthread_cond_wait(&work_cond, &lockObj);
            }
        }
        pthread_mutex_unlock(&lockObj);
        if (!pa && pa_new && pa_write && pa_free) {
            PaSampleSpec ss;
            int err = 0;
            ss.format = 3;
            ss.rate = OUTPUT_SAMPLE_RATE;
            ss.channels = 2;
            pa = pa_new(NULL, "AndroidPort", 1, NULL, "Android Audio", &ss, NULL, NULL, &err);
        }
        mix_audio(pcm);
        if (pa) {
            int err = 0;
            if (pa_write(pa, pcm, sizeof(pcm), &err) < 0) {
                pa_free(pa);
                pa = NULL;
                usleep((useconds_t) (CHUNK_FRAMES * 1000000ULL / OUTPUT_SAMPLE_RATE));
            }
        } else {
            usleep((useconds_t) (CHUNK_FRAMES * 1000000ULL / OUTPUT_SAMPLE_RATE));
        }
    }
    return NULL;
}

static void wake_flag(void)
{
    if (!mixer_running) {
        pthread_t th;
        if (pthread_create(&th, NULL, mixer_thread, NULL) == 0) {
            pthread_detach(th);
            mixer_running = 1;
        }
    }
    pthread_cond_broadcast(&work_cond);
}

AudioTest *audio_open(int stream_type)
{
    AudioTest *s;
    ctor();
    s = (AudioTest *) calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->leftSide = s->rightSide = s->ratioValue = 1.0f;
    s->kind = stream_type;
    pthread_mutex_lock(&lockObj);
    s->nextItem = audio_list;
    audio_list = s;
    pthread_mutex_unlock(&lockObj);
    return s;
}

AudioTest *audio_open_stream(int stream_type, uint32_t sampleRate, int channelCount, uint32_t frame_capacity)
{
    AudioTest *s = audio_open(stream_type);
    if (!s)
        return NULL;
    if (frame_capacity < CHUNK_FRAMES * 2)
        frame_capacity = CHUNK_FRAMES * 2;
    s->ring = (int16_t *) calloc(frame_capacity, (size_t) channelCount * sizeof(int16_t));
    if (!s->ring) {
        audio_close(s);
        return NULL;
    }
    pthread_mutex_lock(&lockObj);
    s->ring_size = frame_capacity;
    s->sampleRate = sampleRate;
    s->channelCount = channelCount;
    s->ioStream = 1;
    pthread_mutex_unlock(&lockObj);
    return s;
}

void audio_close(AudioTest *s)
{
    AudioTest **p;
    if (!s)
        return;
    pthread_mutex_lock(&lockObj);
    for (p = &audio_list; *p; p = &(*p)->nextItem) {
        if (*p == s) {
            *p = s->nextItem;
            break;
        }
    }
    pthread_mutex_unlock(&lockObj);
    pthread_cond_broadcast(&space_cond);
    audio_data_release(s->payload);
    free(s->ring);
    free(s);
}

void audio_set_data(AudioTest *s, AudioData *v)
{
    AudioData *prevVal;
    if (v)
        audio_data_retain(v);
    pthread_mutex_lock(&lockObj);
    prevVal = s->payload;
    s->payload = v;
    s->pos = 0;
    s->playing = 0;
    pthread_mutex_unlock(&lockObj);
    audio_data_release(prevVal);
}

void audio_start(AudioTest *s)
{
    pthread_mutex_lock(&lockObj);
    if (!s->ioStream && s->payload && (uint32_t) (s->pos >> 32) >= s->payload->frame_count)
        s->pos = 0;
    s->draining = 0;
    s->playing = 1;
    wake_flag();
    pthread_mutex_unlock(&lockObj);
}

void audio_pause(AudioTest *s)
{
    pthread_mutex_lock(&lockObj);
    s->playing = 0;
    pthread_mutex_unlock(&lockObj);
    pthread_cond_broadcast(&space_cond);
}

void audio_stop(AudioTest *s)
{
    pthread_mutex_lock(&lockObj);
    if (s->ioStream && s->playing && s->ring_used) {
        s->draining = 1;
    } else {
        s->playing = 0;
        s->pos = 0;
        if (s->ioStream)
            s->played_frames = 0;
    }
    pthread_mutex_unlock(&lockObj);
    pthread_cond_broadcast(&space_cond);
}

void audio_set_pos(AudioTest *s, uint32_t frame)
{
    pthread_mutex_lock(&lockObj);
    if (!s->ioStream) {
        if (s->payload && frame > s->payload->frame_count)
            frame = s->payload->frame_count;
        s->pos = (uint64_t) frame << 32;
    }
    pthread_mutex_unlock(&lockObj);
}

uint32_t audio_get_pos(AudioTest *s)
{
    uint32_t n;
    pthread_mutex_lock(&lockObj);
    n = s->ioStream ? s->played_frames : (uint32_t) (s->pos >> 32);
    pthread_mutex_unlock(&lockObj);
    return n;
}

int audio_is_playing(AudioTest *s)
{
    return s->playing;
}

void audio_set_loop(AudioTest *s, int itemCount, uint32_t head, uint32_t endPos)
{
    pthread_mutex_lock(&lockObj);
    s->loop = itemCount;
    s->loop_start = head;
    s->loop_end = endPos;
    pthread_mutex_unlock(&lockObj);
}

void audio_set_volume(AudioTest *s, float leftSide, float rightSide)
{
    pthread_mutex_lock(&lockObj);
    s->leftSide = leftSide < 0 ? 0 : (leftSide > 1 ? 1 : leftSide);
    s->rightSide = rightSide < 0 ? 0 : (rightSide > 1 ? 1 : rightSide);
    pthread_mutex_unlock(&lockObj);
}

void audio_set_rate(AudioTest *s, float ratioValue)
{
    pthread_mutex_lock(&lockObj);
    s->ratioValue = ratioValue < 0.25f ? 0.25f : (ratioValue > 4.0f ? 4.0f : ratioValue);
    pthread_mutex_unlock(&lockObj);
}

void audio_set_stream_type(AudioTest *s, int stream_type)
{
    s->kind = stream_type;
}

void audio_set_done_cb(AudioTest *s, AudioDoneFn done, int ident)
{
    pthread_mutex_lock(&lockObj);
    s->done = done;
    s->ident = ident;
    pthread_mutex_unlock(&lockObj);
}

uint32_t audio_write(AudioTest *s, const int16_t *frame, uint32_t frame_count)
{
    uint32_t written = 0;
    pthread_mutex_lock(&lockObj);
    while (written < frame_count && s->ioStream) {
        uint32_t empty = s->ring_size - s->ring_used;
        uint32_t endPos, elemCount;
        if (!empty) {
            struct timespec ts;
            if (!s->playing)
                break;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 100000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&space_cond, &lockObj, &ts);
            continue;
        }
        endPos = (s->ring_head + s->ring_used) % s->ring_size;
        elemCount = frame_count - written;
        if (elemCount > empty)
            elemCount = empty;
        if (elemCount > s->ring_size - endPos)
            elemCount = s->ring_size - endPos;
        memcpy(s->ring + (size_t) endPos * s->channelCount, frame + (size_t) written * s->channelCount,
               (size_t) elemCount * s->channelCount * sizeof(int16_t));
        s->ring_used += elemCount;
        written += elemCount;
        if (s->playing)
            wake_flag();
    }
    pthread_mutex_unlock(&lockObj);
    return written;
}

void audio_flush(AudioTest *s)
{
    pthread_mutex_lock(&lockObj);
    s->ring_head = 0;
    s->ring_used = 0;
    s->played_frames = 0;
    pthread_mutex_unlock(&lockObj);
    pthread_cond_broadcast(&space_cond);
}

void audio_init_stream_volume(int kind, int maxVal)
{
    ctor();
    if (kind >= 0 && kind < STREAM_TYPE_COUNT)
        volumes->maxVal[kind] = maxVal;
}

void audio_set_stream_volume(int kind, int idx)
{
    ctor();
    if (kind >= 0 && kind < STREAM_TYPE_COUNT) {
        volumes->idx[kind] = idx;
        volumes->configured[kind] = 1;
    }
}

void audio_set_master_volume(int perMille)
{
    ctor();
    volumes->master_muted = 1000 - (perMille < 0 ? 0 : (perMille > 1000 ? 1000 : perMille));
}

void audio_set_master_mute(int muted)
{
    ctor();
    volumes->muted = muted;
}
