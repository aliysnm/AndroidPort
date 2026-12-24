#ifndef ANDROIDPORT_AUDIO_ENGINE_H
#define ANDROIDPORT_AUDIO_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AudioData {
    int16_t *frame;
    uint32_t frame_count;
    uint32_t sampleRate;
    int channelCount;
    volatile long refCount;
} AudioData;

typedef struct AudioTest AudioTest;
typedef void (*AudioDoneFn)(int ident);

AudioData *audio_data_new(int16_t *frame, uint32_t frame_count, uint32_t sampleRate, int channelCount);
void audio_data_retain(AudioData *v);
void audio_data_release(AudioData *v);

AudioData *audio_decode(const uint8_t *payload, size_t span);
AudioData *audio_decode_url(const char *addr);

AudioTest *audio_open(int stream_type);
AudioTest *audio_open_stream(int stream_type, uint32_t sampleRate, int channelCount, uint32_t frame_capacity);
void audio_close(AudioTest *s);
void audio_set_data(AudioTest *s, AudioData *v);
void audio_start(AudioTest *s);
void audio_pause(AudioTest *s);
void audio_stop(AudioTest *s);
void audio_set_pos(AudioTest *s, uint32_t frame);
uint32_t audio_get_pos(AudioTest *s);
int audio_is_playing(AudioTest *s);
void audio_set_loop(AudioTest *s, int itemCount, uint32_t head, uint32_t endPos);
void audio_set_volume(AudioTest *s, float leftSide, float rightSide);
void audio_set_rate(AudioTest *s, float ratioValue);
void audio_set_stream_type(AudioTest *s, int stream_type);
void audio_set_done_cb(AudioTest *s, AudioDoneFn done, int ident);
uint32_t audio_write(AudioTest *s, const int16_t *frame, uint32_t frame_count);
void audio_flush(AudioTest *s);

void audio_init_stream_volume(int kind, int maxVal);
void audio_set_stream_volume(int kind, int idx);
void audio_set_master_volume(int perMille);
void audio_set_master_mute(int muted);

#ifdef __cplusplus
}
#endif

#endif
