#ifndef ANDROIDPORT_VIDEO_HOOK_H
#define ANDROIDPORT_VIDEO_HOOK_H

#include <jni.h>
#include "../camera/video.h"

typedef struct VideoSource {
    long long (*position)(int player, unsigned generation);
    int (*surface)(JNIEnv* env, int player, unsigned generation, unsigned* serial, jobject* surface);
} VideoSource;

typedef void (*VideoStart)(Video* video, int player, unsigned generation, const VideoSource* source);

extern "C" void video_renderer_set(VideoStart start);

#endif
