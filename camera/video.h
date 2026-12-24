#ifndef ANDROIDPORT_VIDEO_H
#define ANDROIDPORT_VIDEO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Video Video;

Video* video_open(const void* data, size_t size);
int video_width(const Video* video);
int video_height(const Video* video);
long long video_duration_ms(const Video* video);
int video_next(Video* video, long long* time_ms);
const uint32_t* video_pixels(const Video* video);
void video_seek(Video* video, long long time_ms);
void video_close(Video* video);

#ifdef __cplusplus
}
#endif

#endif
