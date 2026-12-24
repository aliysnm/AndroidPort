#ifndef ANDROIDPORT_RECORDER_H
#define ANDROIDPORT_RECORDER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Recorder Recorder;
typedef int (*RecorderSink)(void* context, const void* data, size_t size);

Recorder* recorder_start(int width, int height, int fps, int video_bitrate, int with_audio);
void recorder_frame(Recorder* recorder, const uint32_t* rgba, int width, int height);
int recorder_amplitude(Recorder* recorder);
long long recorder_elapsed_ms(Recorder* recorder);
int recorder_stop(Recorder* recorder, RecorderSink sink, void* context);

#ifdef __cplusplus
}
#endif

#endif
