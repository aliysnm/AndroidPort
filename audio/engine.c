#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

#define OUTPUT_SAMPLE_RATE 44100
#define CHUNK_FRAMES 1024
#define CHUNK_COUNT 4
#define STREAM_TYPE_COUNT 12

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
    LONG maxVal[STREAM_TYPE_COUNT];
    LONG idx[STREAM_TYPE_COUNT];
    LONG configured[STREAM_TYPE_COUNT];
    LONG master_muted;
    LONG muted;
} VolumeLevels;

static CRITICAL_SECTION lockObj;
static CONDITION_VARIABLE work_cond;
static CONDITION_VARIABLE space_cond;
static AudioTest *audio_list;
static VolumeLevels *volumes;
static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
static int mixer_running;
static HANDLE record_file = INVALID_HANDLE_VALUE;

static BOOL CALLBACK init_engine(PINIT_ONCE one, PVOID payload, PVOID *ctx)
{
    static VolumeLevels local;
    HANDLE field;
    (void) one;
    (void) payload;
    (void) ctx;
    InitializeCriticalSection(&lockObj);
    InitializeConditionVariable(&work_cond);
    InitializeConditionVariable(&space_cond);
    field = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(VolumeLevels), "Local\\AndroidPort.audio");
    volumes = field ? (VolumeLevels *) MapViewOfFile(field, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(VolumeLevels)) : NULL;
    if (!volumes)
        volumes = &local;
    return TRUE;
}

static void ctor(void)
{
    InitOnceExecuteOnce(&init_once, init_engine, NULL, NULL);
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
    InterlockedIncrement(&v->refCount);
}

void audio_data_release(AudioData *v)
{
    if (v && !InterlockedDecrement(&v->refCount)) {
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
    EnterCriticalSection(&lockObj);
    for (s = audio_list; s; s = s->nextItem) {
        if (!s->playing)
            continue;
        if (s->ioStream)
            mix_from_stream(s, total, CHUNK_FRAMES, stream_gain(s->kind));
        else if (s->payload)
            mix_from_buf(s, total, CHUNK_FRAMES, stream_gain(s->kind));
    }
    LeaveCriticalSection(&lockObj);
    WakeAllConditionVariable(&space_cond);
    for (i = 0; i < CHUNK_FRAMES * 2; i++)
        output[i] = (int16_t) (total[i] > 32767 ? 32767 : (total[i] < -32768 ? -32768 : total[i]));
    if (record_file != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(record_file, output, CHUNK_FRAMES * 2 * sizeof(int16_t), &written, NULL);
    }
}

static DWORD WINAPI mixer_thread(LPVOID payload)
{
    static int16_t audio_bufs[CHUNK_COUNT][CHUNK_FRAMES * 2];
    static WAVEHDR headers[CHUNK_COUNT];
    WAVEFORMATEX fmt = { WAVE_FORMAT_PCM, 2, OUTPUT_SAMPLE_RATE, OUTPUT_SAMPLE_RATE * 4, 4, 16, 0 };
    HANDLE event = CreateEventA(NULL, FALSE, FALSE, NULL);
    HWAVEOUT waveOut = NULL;
    int i;
    (void) payload;
    {
        char file_path[MAX_PATH];
        DWORD span = GetEnvironmentVariableA("COMPAT_AUDIO_RECORD", file_path, sizeof(file_path));
        if (span && span < sizeof(file_path))
            record_file = CreateFileA(file_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    }
    for (;;) {
        int empty = 0;
        EnterCriticalSection(&lockObj);
        while (!has_active()) {
            if (waveOut) {
                if (!SleepConditionVariableCS(&work_cond, &lockObj, 60000) && !has_active()) {
                    LeaveCriticalSection(&lockObj);
                    waveOutReset(waveOut);
                    for (i = 0; i < CHUNK_COUNT; i++)
                        waveOutUnprepareHeader(waveOut, &headers[i], sizeof(headers[i]));
                    waveOutClose(waveOut);
                    waveOut = NULL;
                    EnterCriticalSection(&lockObj);
                }
            } else {
                SleepConditionVariableCS(&work_cond, &lockObj, INFINITE);
            }
        }
        LeaveCriticalSection(&lockObj);
        if (!waveOut) {
            if (waveOutOpen(&waveOut, WAVE_MAPPER, &fmt, (DWORD_PTR) event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
                waveOut = NULL;
                mix_audio(audio_bufs[0]);
                Sleep(CHUNK_FRAMES * 1000 / OUTPUT_SAMPLE_RATE);
                continue;
            }
            memset(headers, 0, sizeof(headers));
            for (i = 0; i < CHUNK_COUNT; i++) {
                headers[i].lpData = (LPSTR) audio_bufs[i];
                headers[i].dwBufferLength = sizeof(audio_bufs[i]);
                waveOutPrepareHeader(waveOut, &headers[i], sizeof(headers[i]));
                headers[i].dwFlags |= WHDR_DONE;
            }
        }
        for (i = 0; i < CHUNK_COUNT; i++) {
            if (!(headers[i].dwFlags & WHDR_DONE))
                continue;
            mix_audio(audio_bufs[i]);
            headers[i].dwFlags &= ~WHDR_DONE;
            waveOutWrite(waveOut, &headers[i], sizeof(headers[i]));
            empty++;
        }
        if (!empty)
            WaitForSingleObject(event, 100);
    }
    return 0;
}

static void wake_flag(void)
{
    if (!mixer_running) {
        HANDLE thread = CreateThread(NULL, 0, mixer_thread, NULL, 0, NULL);
        if (thread) {
            SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);
            CloseHandle(thread);
            mixer_running = 1;
        }
    }
    WakeAllConditionVariable(&work_cond);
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
    EnterCriticalSection(&lockObj);
    s->nextItem = audio_list;
    audio_list = s;
    LeaveCriticalSection(&lockObj);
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
    EnterCriticalSection(&lockObj);
    s->ring_size = frame_capacity;
    s->sampleRate = sampleRate;
    s->channelCount = channelCount;
    s->ioStream = 1;
    LeaveCriticalSection(&lockObj);
    return s;
}

void audio_close(AudioTest *s)
{
    AudioTest **p;
    if (!s)
        return;
    EnterCriticalSection(&lockObj);
    for (p = &audio_list; *p; p = &(*p)->nextItem) {
        if (*p == s) {
            *p = s->nextItem;
            break;
        }
    }
    LeaveCriticalSection(&lockObj);
    WakeAllConditionVariable(&space_cond);
    audio_data_release(s->payload);
    free(s->ring);
    free(s);
}

void audio_set_data(AudioTest *s, AudioData *v)
{
    AudioData *prevVal;
    if (v)
        audio_data_retain(v);
    EnterCriticalSection(&lockObj);
    prevVal = s->payload;
    s->payload = v;
    s->pos = 0;
    s->playing = 0;
    LeaveCriticalSection(&lockObj);
    audio_data_release(prevVal);
}

void audio_start(AudioTest *s)
{
    EnterCriticalSection(&lockObj);
    if (!s->ioStream && s->payload && (uint32_t) (s->pos >> 32) >= s->payload->frame_count)
        s->pos = 0;
    s->draining = 0;
    s->playing = 1;
    wake_flag();
    LeaveCriticalSection(&lockObj);
}

void audio_pause(AudioTest *s)
{
    EnterCriticalSection(&lockObj);
    s->playing = 0;
    LeaveCriticalSection(&lockObj);
    WakeAllConditionVariable(&space_cond);
}

void audio_stop(AudioTest *s)
{
    EnterCriticalSection(&lockObj);
    if (s->ioStream && s->playing && s->ring_used) {
        s->draining = 1;
    } else {
        s->playing = 0;
        s->pos = 0;
        if (s->ioStream)
            s->played_frames = 0;
    }
    LeaveCriticalSection(&lockObj);
    WakeAllConditionVariable(&space_cond);
}

void audio_set_pos(AudioTest *s, uint32_t frame)
{
    EnterCriticalSection(&lockObj);
    if (!s->ioStream) {
        if (s->payload && frame > s->payload->frame_count)
            frame = s->payload->frame_count;
        s->pos = (uint64_t) frame << 32;
    }
    LeaveCriticalSection(&lockObj);
}

uint32_t audio_get_pos(AudioTest *s)
{
    uint32_t n;
    EnterCriticalSection(&lockObj);
    n = s->ioStream ? s->played_frames : (uint32_t) (s->pos >> 32);
    LeaveCriticalSection(&lockObj);
    return n;
}

int audio_is_playing(AudioTest *s)
{
    return s->playing;
}

void audio_set_loop(AudioTest *s, int itemCount, uint32_t head, uint32_t endPos)
{
    EnterCriticalSection(&lockObj);
    s->loop = itemCount;
    s->loop_start = head;
    s->loop_end = endPos;
    LeaveCriticalSection(&lockObj);
}

void audio_set_volume(AudioTest *s, float leftSide, float rightSide)
{
    EnterCriticalSection(&lockObj);
    s->leftSide = leftSide < 0 ? 0 : (leftSide > 1 ? 1 : leftSide);
    s->rightSide = rightSide < 0 ? 0 : (rightSide > 1 ? 1 : rightSide);
    LeaveCriticalSection(&lockObj);
}

void audio_set_rate(AudioTest *s, float ratioValue)
{
    EnterCriticalSection(&lockObj);
    s->ratioValue = ratioValue < 0.25f ? 0.25f : (ratioValue > 4.0f ? 4.0f : ratioValue);
    LeaveCriticalSection(&lockObj);
}

void audio_set_stream_type(AudioTest *s, int stream_type)
{
    s->kind = stream_type;
}

void audio_set_done_cb(AudioTest *s, AudioDoneFn done, int ident)
{
    EnterCriticalSection(&lockObj);
    s->done = done;
    s->ident = ident;
    LeaveCriticalSection(&lockObj);
}

uint32_t audio_write(AudioTest *s, const int16_t *frame, uint32_t frame_count)
{
    uint32_t written = 0;
    EnterCriticalSection(&lockObj);
    while (written < frame_count && s->ioStream) {
        uint32_t empty = s->ring_size - s->ring_used;
        uint32_t endPos, elemCount;
        if (!empty) {
            if (!s->playing)
                break;
            SleepConditionVariableCS(&space_cond, &lockObj, 100);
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
    LeaveCriticalSection(&lockObj);
    return written;
}

void audio_flush(AudioTest *s)
{
    EnterCriticalSection(&lockObj);
    s->ring_head = 0;
    s->ring_used = 0;
    s->played_frames = 0;
    LeaveCriticalSection(&lockObj);
    WakeAllConditionVariable(&space_cond);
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
