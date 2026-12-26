#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "video.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

struct MemReader {
    uint8_t *data;
    size_t size;
    size_t pos;
};

struct Video {
    MemReader mem;
    AVIOContext *avio;
    AVFormatContext *fmt;
    AVCodecContext *dec;
    SwsContext *sws;
    AVPacket *pkt;
    AVFrame *frame;
    int stream_idx;
    int width;
    int height;
    long long duration_ms;
    uint32_t *rgba;
};

static int v_read(void *opaque, uint8_t *buf, int buf_size)
{
    MemReader *m = (MemReader *) opaque;
    size_t avail = m->size - m->pos;
    if (!avail)
        return AVERROR_EOF;
    if ((size_t) buf_size > avail)
        buf_size = (int) avail;
    memcpy(buf, m->data + m->pos, (size_t) buf_size);
    m->pos += (size_t) buf_size;
    return buf_size;
}

static int64_t v_seek(void *opaque, int64_t offset, int whence)
{
    MemReader *m = (MemReader *) opaque;
    if (whence == AVSEEK_SIZE)
        return (int64_t) m->size;
    int64_t next = whence == SEEK_SET ? offset : (whence == SEEK_CUR ? (int64_t) m->pos + offset : (int64_t) m->size + offset);
    if (next < 0 || (size_t) next > m->size)
        return -1;
    m->pos = (size_t) next;
    return next;
}

extern "C" Video *video_open(const void *data, size_t size)
{
    if (!data || !size)
        return NULL;
    Video *v = (Video *) calloc(1, sizeof(*v));
    if (!v)
        return NULL;
    v->mem.data = (uint8_t *) malloc(size);
    if (!v->mem.data) {
        free(v);
        return NULL;
    }
    memcpy(v->mem.data, data, size);
    v->mem.size = size;
    uint8_t *io_buf = (uint8_t *) av_malloc(32768);
    if (!io_buf) {
        video_close(v);
        return NULL;
    }
    v->avio = avio_alloc_context(io_buf, 32768, 0, &v->mem, v_read, NULL, v_seek);
    if (!v->avio) {
        av_free(io_buf);
        video_close(v);
        return NULL;
    }
    v->fmt = avformat_alloc_context();
    if (!v->fmt) {
        video_close(v);
        return NULL;
    }
    v->fmt->pb = v->avio;
    v->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (avformat_open_input(&v->fmt, NULL, NULL, NULL) != 0) {
        v->fmt = NULL;
        video_close(v);
        return NULL;
    }
    if (avformat_find_stream_info(v->fmt, NULL) < 0) {
        video_close(v);
        return NULL;
    }
    v->stream_idx = av_find_best_stream(v->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (v->stream_idx < 0) {
        video_close(v);
        return NULL;
    }
    AVCodecParameters *par = v->fmt->streams[v->stream_idx]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    if (!codec) {
        video_close(v);
        return NULL;
    }
    v->dec = avcodec_alloc_context3(codec);
    if (!v->dec || avcodec_parameters_to_context(v->dec, par) < 0 || avcodec_open2(v->dec, codec, NULL) < 0) {
        video_close(v);
        return NULL;
    }
    v->width = v->dec->width;
    v->height = v->dec->height;
    if (v->fmt->duration != AV_NOPTS_VALUE && v->fmt->duration > 0)
        v->duration_ms = (long long) (v->fmt->duration / 1000);
    v->rgba = (uint32_t *) calloc((size_t) v->width * (size_t) v->height, sizeof(uint32_t));
    v->pkt = av_packet_alloc();
    v->frame = av_frame_alloc();
    v->sws = sws_getContext(v->width, v->height, v->dec->pix_fmt,
                            v->width, v->height, AV_PIX_FMT_RGBA,
                            SWS_BILINEAR, NULL, NULL, NULL);
    if (!v->rgba || !v->pkt || !v->frame || !v->sws) {
        video_close(v);
        return NULL;
    }
    return v;
}

extern "C" int video_width(const Video *video)
{
    return video ? video->width : 0;
}

extern "C" int video_height(const Video *video)
{
    return video ? video->height : 0;
}

extern "C" long long video_duration_ms(const Video *video)
{
    return video ? video->duration_ms : 0;
}

extern "C" int video_next(Video *video, long long *time_ms)
{
    if (!video)
        return 0;
    for (;;) {
        int r = avcodec_receive_frame(video->dec, video->frame);
        if (r == 0) {
            uint8_t *dst[4] = { (uint8_t *) video->rgba, NULL, NULL, NULL };
            int stride[4] = { video->width * 4, 0, 0, 0 };
            sws_scale(video->sws, video->frame->data, video->frame->linesize, 0, video->height, dst, stride);
            if (time_ms) {
                int64_t pts = video->frame->best_effort_timestamp;
                if (pts != AV_NOPTS_VALUE) {
                    AVRational tb = video->fmt->streams[video->stream_idx]->time_base;
                    *time_ms = (long long) (av_rescale_q(pts, tb, (AVRational) { 1, 1000 }));
                }
            }
            return 1;
        }
        if (r != AVERROR(EAGAIN))
            return 0;
        if (av_read_frame(video->fmt, video->pkt) < 0) {
            avcodec_send_packet(video->dec, NULL);
            continue;
        }
        if (video->pkt->stream_index == video->stream_idx)
            avcodec_send_packet(video->dec, video->pkt);
        av_packet_unref(video->pkt);
    }
}

extern "C" const uint32_t *video_pixels(const Video *video)
{
    return video ? video->rgba : NULL;
}

extern "C" void video_seek(Video *video, long long time_ms)
{
    if (!video)
        return;
    int64_t target = (int64_t) time_ms * 1000;
    av_seek_frame(video->fmt, -1, target, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(video->dec);
}

extern "C" void video_close(Video *video)
{
    if (!video)
        return;
    if (video->sws)
        sws_freeContext(video->sws);
    if (video->frame)
        av_frame_free(&video->frame);
    if (video->pkt)
        av_packet_free(&video->pkt);
    if (video->dec)
        avcodec_free_context(&video->dec);
    if (video->fmt)
        avformat_close_input(&video->fmt);
    if (video->avio) {
        av_free(video->avio->buffer);
        avio_context_free(&video->avio);
    }
    free(video->mem.data);
    free(video->rgba);
    free(video);
}
