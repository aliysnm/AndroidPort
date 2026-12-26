#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "recorder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

struct Recorder {
    char path[256];
    AVFormatContext *fmt;
    AVStream *stream;
    AVCodecContext *enc;
    SwsContext *sws;
    AVFrame *frame;
    AVPacket *pkt;
    int width;
    int height;
    int fps;
    int src_w;
    int src_h;
    int64_t start_ns;
    int64_t frame_index;
    pthread_mutex_t lock;
};

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static unsigned int rec_seq = 0;

extern "C" Recorder *recorder_start(int width, int height, int fps, int video_bitrate, int with_audio)
{
    (void) with_audio;
    Recorder *r = (Recorder *) calloc(1, sizeof(*r));
    if (!r)
        return NULL;
    r->width = width > 0 ? width : 640;
    r->height = height > 0 ? height : 480;
    r->fps = fps > 0 ? fps : 30;
    pthread_mutex_init(&r->lock, NULL);
    snprintf(r->path, sizeof(r->path), "/tmp/androidport-rec-%d-%u.mp4", (int) getpid(),
             __atomic_add_fetch(&rec_seq, 1, __ATOMIC_RELAXED));
    if (avformat_alloc_output_context2(&r->fmt, NULL, "mp4", r->path) < 0 || !r->fmt) {
        free(r);
        return NULL;
    }
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    if (!codec)
        codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    if (!codec) {
        avformat_free_context(r->fmt);
        free(r);
        return NULL;
    }
    r->stream = avformat_new_stream(r->fmt, NULL);
    r->enc = avcodec_alloc_context3(codec);
    if (!r->stream || !r->enc) {
        avformat_free_context(r->fmt);
        free(r);
        return NULL;
    }
    r->enc->width = r->width;
    r->enc->height = r->height;
    r->enc->time_base = (AVRational) { 1, r->fps };
    r->enc->framerate = (AVRational) { r->fps, 1 };
    r->enc->pix_fmt = AV_PIX_FMT_YUV420P;
    r->enc->bit_rate = video_bitrate > 0 ? video_bitrate : 2000000;
    r->enc->gop_size = r->fps;
    if (r->fmt->oformat->flags & AVFMT_GLOBALHEADER)
        r->enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (avcodec_open2(r->enc, codec, NULL) < 0 ||
        avcodec_parameters_from_context(r->stream->codecpar, r->enc) < 0 ||
        avio_open(&r->fmt->pb, r->path, AVIO_FLAG_WRITE) < 0 ||
        avformat_write_header(r->fmt, NULL) < 0) {
        if (r->fmt->pb)
            avio_closep(&r->fmt->pb);
        avcodec_free_context(&r->enc);
        avformat_free_context(r->fmt);
        unlink(r->path);
        free(r);
        return NULL;
    }
    r->stream->time_base = r->enc->time_base;
    r->frame = av_frame_alloc();
    r->frame->format = r->enc->pix_fmt;
    r->frame->width = r->width;
    r->frame->height = r->height;
    av_frame_get_buffer(r->frame, 0);
    r->pkt = av_packet_alloc();
    r->start_ns = now_ns();
    return r;
}

static void drain_encoder(Recorder *r)
{
    while (avcodec_receive_packet(r->enc, r->pkt) == 0) {
        av_packet_rescale_ts(r->pkt, r->enc->time_base, r->stream->time_base);
        r->pkt->stream_index = r->stream->index;
        av_interleaved_write_frame(r->fmt, r->pkt);
        av_packet_unref(r->pkt);
    }
}

extern "C" void recorder_frame(Recorder *recorder, const uint32_t *rgba, int width, int height)
{
    if (!recorder || !rgba || width <= 0 || height <= 0)
        return;
    pthread_mutex_lock(&recorder->lock);
    if (!recorder->sws || recorder->src_w != width || recorder->src_h != height) {
        if (recorder->sws)
            sws_freeContext(recorder->sws);
        recorder->sws = sws_getContext(width, height, AV_PIX_FMT_RGBA,
                                       recorder->width, recorder->height, AV_PIX_FMT_YUV420P,
                                       SWS_FAST_BILINEAR, NULL, NULL, NULL);
        recorder->src_w = width;
        recorder->src_h = height;
    }
    if (recorder->sws && av_frame_make_writable(recorder->frame) == 0) {
        const uint8_t *src[4] = { (const uint8_t *) rgba, NULL, NULL, NULL };
        int stride[4] = { width * 4, 0, 0, 0 };
        sws_scale(recorder->sws, src, stride, 0, height, recorder->frame->data, recorder->frame->linesize);
        recorder->frame->pts = recorder->frame_index++;
        if (avcodec_send_frame(recorder->enc, recorder->frame) == 0)
            drain_encoder(recorder);
    }
    pthread_mutex_unlock(&recorder->lock);
}

extern "C" int recorder_amplitude(Recorder *recorder)
{
    (void) recorder;
    return 0;
}

extern "C" long long recorder_elapsed_ms(Recorder *recorder)
{
    if (!recorder)
        return 0;
    return (long long) ((now_ns() - recorder->start_ns) / 1000000LL);
}

extern "C" int recorder_stop(Recorder *recorder, RecorderSink sink, void *context)
{
    int ok = 1;
    if (!recorder)
        return 0;
    pthread_mutex_lock(&recorder->lock);
    if (avcodec_send_frame(recorder->enc, NULL) == 0)
        drain_encoder(recorder);
    av_write_trailer(recorder->fmt);
    avio_closep(&recorder->fmt->pb);
    pthread_mutex_unlock(&recorder->lock);

    if (sink) {
        int fd = open(recorder->path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            uint8_t buf[65536];
            ssize_t n;
            while ((n = read(fd, buf, sizeof(buf))) > 0) {
                if (!sink(context, buf, (size_t) n)) {
                    ok = 0;
                    break;
                }
            }
            close(fd);
        } else {
            ok = 0;
        }
    }
    unlink(recorder->path);
    if (recorder->sws)
        sws_freeContext(recorder->sws);
    av_frame_free(&recorder->frame);
    av_packet_free(&recorder->pkt);
    avcodec_free_context(&recorder->enc);
    avformat_free_context(recorder->fmt);
    pthread_mutex_destroy(&recorder->lock);
    free(recorder);
    return ok;
}
