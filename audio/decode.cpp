#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

extern "C" {
#include "ivorbisfile.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t) (p[0] | ((uint16_t) p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static AudioData *decode_wav(const uint8_t *data, size_t size)
{
    size_t pos = 12;
    int fmt = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    if (size < 44 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4))
        return NULL;
    while (pos + 8 <= size) {
        uint32_t len = le32(data + pos + 4);
        const uint8_t *chunk = data + pos + 8;
        if (len > size - (pos + 8))
            len = (uint32_t) (size - (pos + 8));
        if (!memcmp(data + pos, "fmt ", 4) && len >= 16) {
            fmt = le16(chunk);
            channels = le16(chunk + 2);
            rate = le32(chunk + 4);
            bits = le16(chunk + 14);
        } else if (!memcmp(data + pos, "data", 4) && rate && (channels == 1 || channels == 2)) {
            int bytes = bits / 8;
            if (bytes > 0) {
                uint32_t frames = len / (uint32_t) (bytes * channels);
                int16_t *pcm = (int16_t *) malloc((size_t) frames * channels * sizeof(int16_t));
                if (!pcm)
                    return NULL;
                size_t total = (size_t) frames * channels;
                if (fmt == 1 && bits == 8) {
                    for (size_t i = 0; i < total; i++)
                        pcm[i] = (int16_t) (((int) chunk[i] - 128) << 8);
                    return audio_data_new(pcm, frames, rate, channels);
                } else if (fmt == 1 && bits == 16) {
                    memcpy(pcm, chunk, total * sizeof(int16_t));
                    return audio_data_new(pcm, frames, rate, channels);
                } else if (fmt == 1 && bits == 24) {
                    for (size_t i = 0; i < total; i++) {
                        int32_t v = (int32_t) chunk[3 * i + 1] | ((int32_t) (int8_t) chunk[3 * i + 2] << 8);
                        pcm[i] = (int16_t) v;
                    }
                    return audio_data_new(pcm, frames, rate, channels);
                } else if (fmt == 1 && bits == 32) {
                    for (size_t i = 0; i < total; i++) {
                        int32_t v = (int32_t) le32(chunk + 4 * i);
                        pcm[i] = (int16_t) (v >> 16);
                    }
                    return audio_data_new(pcm, frames, rate, channels);
                } else if (fmt == 3 && bits == 32) {
                    for (size_t i = 0; i < total; i++) {
                        float f = 0;
                        memcpy(&f, chunk + 4 * i, 4);
                        if (f > 1.0f) f = 1.0f;
                        if (f < -1.0f) f = -1.0f;
                        pcm[i] = (int16_t) (f * 32767.0f);
                    }
                    return audio_data_new(pcm, frames, rate, channels);
                }
                free(pcm);
            }
        }
        pos += 8 + len + (len & 1);
    }
    return NULL;
}

struct OggMem {
    const uint8_t *data;
    size_t size;
    size_t pos;
};

static size_t ogg_read(void *ptr, size_t size, size_t nmemb, void *src)
{
    OggMem *m = (OggMem *) src;
    size_t avail = m->size - m->pos;
    size_t want = size * nmemb;
    if (want > avail)
        want = (avail / size) * size;
    if (want) {
        memcpy(ptr, m->data + m->pos, want);
        m->pos += want;
    }
    return size ? want / size : 0;
}

static int ogg_seek(void *src, ogg_int64_t offset, int whence)
{
    OggMem *m = (OggMem *) src;
    ogg_int64_t next = whence == SEEK_SET ? offset : (whence == SEEK_CUR ? (ogg_int64_t) m->pos + offset : (ogg_int64_t) m->size + offset);
    if (next < 0 || (size_t) next > m->size)
        return -1;
    m->pos = (size_t) next;
    return 0;
}

static int ogg_close(void *src)
{
    (void) src;
    return 0;
}

static long ogg_tell(void *src)
{
    return (long) ((OggMem *) src)->pos;
}

static AudioData *decode_ogg(const uint8_t *data, size_t size)
{
    if (size < 4 || memcmp(data, "OggS", 4))
        return NULL;
    OggMem mem = { data, size, 0 };
    ov_callbacks cb = { ogg_read, ogg_seek, ogg_close, ogg_tell };
    OggVorbis_File vf;
    if (ov_open_callbacks(&mem, &vf, NULL, 0, cb) != 0)
        return NULL;
    vorbis_info *vi = ov_info(&vf, -1);
    if (!vi || (vi->channels != 1 && vi->channels != 2)) {
        ov_clear(&vf);
        return NULL;
    }
    int channels = vi->channels;
    uint32_t rate = (uint32_t) vi->rate;
    size_t cap = 65536;
    size_t used = 0;
    int16_t *pcm = (int16_t *) malloc(cap * sizeof(int16_t));
    if (!pcm) {
        ov_clear(&vf);
        return NULL;
    }
    char buf[8192];
    int section = 0;
    for (;;) {
        long n = ov_read(&vf, buf, sizeof(buf), &section);
        if (n <= 0)
            break;
        size_t samples = (size_t) n / sizeof(int16_t);
        if (used + samples > cap) {
            while (used + samples > cap)
                cap *= 2;
            int16_t *grown = (int16_t *) realloc(pcm, cap * sizeof(int16_t));
            if (!grown) {
                free(pcm);
                ov_clear(&vf);
                return NULL;
            }
            pcm = grown;
        }
        memcpy(pcm + used, buf, samples * sizeof(int16_t));
        used += samples;
    }
    ov_clear(&vf);
    if (!used) {
        free(pcm);
        return NULL;
    }
    return audio_data_new(pcm, (uint32_t) (used / (size_t) channels), rate, channels);
}

struct AvMem {
    const uint8_t *data;
    size_t size;
    size_t pos;
};

static int av_mem_read(void *opaque, uint8_t *buf, int buf_size)
{
    AvMem *m = (AvMem *) opaque;
    size_t avail = m->size - m->pos;
    if (!avail)
        return AVERROR_EOF;
    if ((size_t) buf_size > avail)
        buf_size = (int) avail;
    memcpy(buf, m->data + m->pos, (size_t) buf_size);
    m->pos += (size_t) buf_size;
    return buf_size;
}

static int64_t av_mem_seek(void *opaque, int64_t offset, int whence)
{
    AvMem *m = (AvMem *) opaque;
    if (whence == AVSEEK_SIZE)
        return (int64_t) m->size;
    int64_t next = whence == SEEK_SET ? offset : (whence == SEEK_CUR ? (int64_t) m->pos + offset : (int64_t) m->size + offset);
    if (next < 0 || (size_t) next > m->size)
        return -1;
    m->pos = (size_t) next;
    return next;
}

static AudioData *decode_ffmpeg_ctx(AVFormatContext *fmt)
{
    if (avformat_find_stream_info(fmt, NULL) < 0)
        return NULL;
    int stream_idx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (stream_idx < 0)
        return NULL;
    AVCodecParameters *par = fmt->streams[stream_idx]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    if (!codec)
        return NULL;
    AVCodecContext *dec = avcodec_alloc_context3(codec);
    if (!dec)
        return NULL;
    if (avcodec_parameters_to_context(dec, par) < 0 || avcodec_open2(dec, codec, NULL) < 0) {
        avcodec_free_context(&dec);
        return NULL;
    }
    int out_ch = dec->channels == 1 ? 1 : 2;
    int64_t out_layout = out_ch == 1 ? AV_CH_LAYOUT_MONO : AV_CH_LAYOUT_STEREO;
    int64_t in_layout = dec->channel_layout ? (int64_t) dec->channel_layout : av_get_default_channel_layout(dec->channels);
    uint32_t rate = (uint32_t) (dec->sample_rate > 0 ? dec->sample_rate : 44100);
    SwrContext *swr = swr_alloc_set_opts(NULL, out_layout, AV_SAMPLE_FMT_S16, (int) rate,
                                         in_layout, dec->sample_fmt, dec->sample_rate, 0, NULL);
    if (!swr || swr_init(swr) < 0) {
        if (swr)
            swr_free(&swr);
        avcodec_free_context(&dec);
        return NULL;
    }
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    size_t cap = 65536;
    size_t used = 0;
    int16_t *pcm = (int16_t *) malloc(cap * sizeof(int16_t));
    while (pcm && av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == stream_idx && avcodec_send_packet(dec, pkt) == 0) {
            while (avcodec_receive_frame(dec, frame) == 0) {
                int dst_samples = swr_get_out_samples(swr, frame->nb_samples);
                size_t need = (size_t) dst_samples * (size_t) out_ch;
                if (used + need > cap) {
                    while (used + need > cap)
                        cap *= 2;
                    int16_t *grown = (int16_t *) realloc(pcm, cap * sizeof(int16_t));
                    if (!grown) {
                        free(pcm);
                        pcm = NULL;
                        break;
                    }
                    pcm = grown;
                }
                uint8_t *out_ptr = (uint8_t *) (pcm + used);
                int got = swr_convert(swr, &out_ptr, dst_samples, (const uint8_t **) frame->extended_data, frame->nb_samples);
                if (got > 0)
                    used += (size_t) got * (size_t) out_ch;
            }
        }
        av_packet_unref(pkt);
    }
    av_frame_free(&frame);
    av_packet_free(&pkt);
    swr_free(&swr);
    avcodec_free_context(&dec);
    if (!pcm || !used) {
        free(pcm);
        return NULL;
    }
    return audio_data_new(pcm, (uint32_t) (used / (size_t) out_ch), rate, out_ch);
}

static AudioData *decode_ffmpeg_mem(const uint8_t *data, size_t size)
{
    AvMem mem = { data, size, 0 };
    uint8_t *io_buf = (uint8_t *) av_malloc(32768);
    if (!io_buf)
        return NULL;
    AVIOContext *avio = avio_alloc_context(io_buf, 32768, 0, &mem, av_mem_read, NULL, av_mem_seek);
    if (!avio) {
        av_free(io_buf);
        return NULL;
    }
    AVFormatContext *fmt = avformat_alloc_context();
    if (!fmt) {
        av_free(avio->buffer);
        avio_context_free(&avio);
        return NULL;
    }
    fmt->pb = avio;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    AudioData *res = NULL;
    if (avformat_open_input(&fmt, NULL, NULL, NULL) == 0) {
        res = decode_ffmpeg_ctx(fmt);
        avformat_close_input(&fmt);
    } else {
        avformat_free_context(fmt);
    }
    av_free(avio->buffer);
    avio_context_free(&avio);
    return res;
}

extern "C" AudioData *audio_decode(const uint8_t *payload, size_t span)
{
    AudioData *res = decode_wav(payload, span);
    if (res)
        return res;
    res = decode_ogg(payload, span);
    if (res)
        return res;
    return decode_ffmpeg_mem(payload, span);
}

extern "C" AudioData *audio_decode_url(const char *addr)
{
    AVFormatContext *fmt = NULL;
    if (!addr || !*addr)
        return NULL;
    if (avformat_open_input(&fmt, addr, NULL, NULL) != 0)
        return NULL;
    AudioData *res = decode_ffmpeg_ctx(fmt);
    avformat_close_input(&fmt);
    return res;
}
