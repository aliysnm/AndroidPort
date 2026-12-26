#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "webcam.h"

struct V4lBuf {
    void *start;
    size_t length;
};

struct Webcam {
    int fake;
    int fd;
    int width;
    int height;
    int stop;
    unsigned sequence;
    uint32_t *frame;
    V4lBuf bufs[4];
    int buf_count;
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
};

static int use_fake(void)
{
    const char *v = getenv("ANDROIDPORT_FAKE_CAMERA");
    return v && atoi(v) != 0;
}

static int probe_device(int index, char *out, size_t size)
{
    int found = 0;
    for (int i = 0; i < 16; i++) {
        char dev[32];
        snprintf(dev, sizeof(dev), "/dev/video%d", i);
        int fd = open(dev, O_RDWR | O_CLOEXEC);
        if (fd < 0)
            continue;
        struct v4l2_capability cap;
        memset(&cap, 0, sizeof(cap));
        int ok = ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 &&
                 ((cap.device_caps ? cap.device_caps : cap.capabilities) & V4L2_CAP_VIDEO_CAPTURE);
        close(fd);
        if (ok) {
            if (found == index) {
                if (out)
                    snprintf(out, size, "%s", dev);
                return 1;
            }
            found++;
        }
    }
    return index < 0 ? found : 0;
}

static inline uint8_t clamp_u8(int v)
{
    return (uint8_t) (v < 0 ? 0 : (v > 255 ? 255 : v));
}

static void yuyv_to_rgba(const uint8_t *src, uint32_t *dst, int w, int h)
{
    int total = w * h;
    for (int i = 0, j = 0; i + 1 < total; i += 2, j += 4) {
        int y0 = src[j] - 16;
        int u = src[j + 1] - 128;
        int y1 = src[j + 2] - 16;
        int v = src[j + 3] - 128;
        int c0 = 298 * y0;
        int c1 = 298 * y1;
        uint8_t r0 = clamp_u8((c0 + 409 * v + 128) >> 8);
        uint8_t g0 = clamp_u8((c0 - 100 * u - 208 * v + 128) >> 8);
        uint8_t b0 = clamp_u8((c0 + 516 * u + 128) >> 8);
        uint8_t r1 = clamp_u8((c1 + 409 * v + 128) >> 8);
        uint8_t g1 = clamp_u8((c1 - 100 * u - 208 * v + 128) >> 8);
        uint8_t b1 = clamp_u8((c1 + 516 * u + 128) >> 8);
        dst[i] = 0xff000000u | ((uint32_t) b0 << 16) | ((uint32_t) g0 << 8) | r0;
        dst[i + 1] = 0xff000000u | ((uint32_t) b1 << 16) | ((uint32_t) g1 << 8) | r1;
    }
}

static void render_fake(uint32_t *rgba, int w, int h, unsigned seq)
{
    static const uint32_t bars[8] = {
        0xffffffffu, 0xff00ffffu, 0xffffff00u, 0xff00ff00u,
        0xffff00ffu, 0xff0000ffu, 0xffff0000u, 0xff101010u
    };
    int bar_x = (int) ((seq * 6) % (unsigned) (w > 0 ? w : 1));
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint32_t c = bars[(x * 8) / (w > 0 ? w : 1)];
            if (x >= bar_x && x < bar_x + 24 && y >= h / 3 && y < (h * 2) / 3)
                c = 0xffffffffu;
            rgba[y * w + x] = c;
        }
    }
}

static void *capture_thread(void *arg)
{
    Webcam *cam = (Webcam *) arg;
    uint32_t *scratch = (uint32_t *) malloc((size_t) cam->width * (size_t) cam->height * sizeof(uint32_t));
    if (!scratch)
        return NULL;
    while (!__atomic_load_n(&cam->stop, __ATOMIC_ACQUIRE)) {
        if (cam->fake) {
            render_fake(scratch, cam->width, cam->height, cam->sequence);
            pthread_mutex_lock(&cam->lock);
            memcpy(cam->frame, scratch, (size_t) cam->width * (size_t) cam->height * sizeof(uint32_t));
            cam->sequence++;
            pthread_cond_broadcast(&cam->cond);
            pthread_mutex_unlock(&cam->lock);
            usleep(33333);
            continue;
        }
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        if (ioctl(cam->fd, VIDIOC_DQBUF, &buf) != 0) {
            usleep(10000);
            continue;
        }
        if (buf.index < (unsigned) cam->buf_count)
            yuyv_to_rgba((const uint8_t *) cam->bufs[buf.index].start, scratch, cam->width, cam->height);
        ioctl(cam->fd, VIDIOC_QBUF, &buf);
        pthread_mutex_lock(&cam->lock);
        memcpy(cam->frame, scratch, (size_t) cam->width * (size_t) cam->height * sizeof(uint32_t));
        cam->sequence++;
        pthread_cond_broadcast(&cam->cond);
        pthread_mutex_unlock(&cam->lock);
    }
    free(scratch);
    return NULL;
}

extern "C" int webcam_count(void)
{
    if (use_fake())
        return 1;
    return probe_device(-1, NULL, 0);
}

extern "C" Webcam *webcam_open(int index, int width, int height)
{
    Webcam *cam = (Webcam *) calloc(1, sizeof(*cam));
    if (!cam)
        return NULL;
    cam->fd = -1;
    cam->width = width > 0 ? width : 640;
    cam->height = height > 0 ? height : 480;
    pthread_mutex_init(&cam->lock, NULL);
    pthread_cond_init(&cam->cond, NULL);

    if (use_fake()) {
        cam->fake = 1;
    } else {
        char dev[32];
        if (!probe_device(index, dev, sizeof(dev))) {
            free(cam);
            return NULL;
        }
        cam->fd = open(dev, O_RDWR | O_CLOEXEC);
        if (cam->fd < 0) {
            free(cam);
            return NULL;
        }
        struct v4l2_format fmt;
        memset(&fmt, 0, sizeof(fmt));
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = (uint32_t) cam->width;
        fmt.fmt.pix.height = (uint32_t) cam->height;
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
        fmt.fmt.pix.field = V4L2_FIELD_NONE;
        if (ioctl(cam->fd, VIDIOC_S_FMT, &fmt) != 0) {
            close(cam->fd);
            free(cam);
            return NULL;
        }
        cam->width = (int) fmt.fmt.pix.width;
        cam->height = (int) fmt.fmt.pix.height;
        struct v4l2_requestbuffers req;
        memset(&req, 0, sizeof(req));
        req.count = 4;
        req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        req.memory = V4L2_MEMORY_MMAP;
        if (ioctl(cam->fd, VIDIOC_REQBUFS, &req) != 0 || req.count == 0) {
            close(cam->fd);
            free(cam);
            return NULL;
        }
        cam->buf_count = (int) (req.count > 4 ? 4 : req.count);
        for (int i = 0; i < cam->buf_count; i++) {
            struct v4l2_buffer buf;
            memset(&buf, 0, sizeof(buf));
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            buf.memory = V4L2_MEMORY_MMAP;
            buf.index = (uint32_t) i;
            if (ioctl(cam->fd, VIDIOC_QUERYBUF, &buf) != 0)
                break;
            cam->bufs[i].length = buf.length;
            cam->bufs[i].start = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, cam->fd, buf.m.offset);
            ioctl(cam->fd, VIDIOC_QBUF, &buf);
        }
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ioctl(cam->fd, VIDIOC_STREAMON, &type) != 0) {
            webcam_close(cam);
            return NULL;
        }
    }
    cam->frame = (uint32_t *) calloc((size_t) cam->width * (size_t) cam->height, sizeof(uint32_t));
    if (!cam->frame) {
        webcam_close(cam);
        return NULL;
    }
    if (pthread_create(&cam->thread, NULL, capture_thread, cam) != 0) {
        webcam_close(cam);
        return NULL;
    }
    return cam;
}

extern "C" int webcam_width(Webcam *camera)
{
    return camera ? camera->width : 0;
}

extern "C" int webcam_height(Webcam *camera)
{
    return camera ? camera->height : 0;
}

extern "C" int webcam_read(Webcam *camera, uint32_t *rgba, unsigned *sequence, int timeout_ms)
{
    if (!camera || !rgba || !sequence)
        return 0;
    pthread_mutex_lock(&camera->lock);
    if (camera->sequence == *sequence) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += timeout_ms / 1000;
        ts.tv_nsec += (long) (timeout_ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&camera->cond, &camera->lock, &ts);
    }
    if (camera->sequence == *sequence) {
        pthread_mutex_unlock(&camera->lock);
        return 0;
    }
    memcpy(rgba, camera->frame, (size_t) camera->width * (size_t) camera->height * sizeof(uint32_t));
    *sequence = camera->sequence;
    pthread_mutex_unlock(&camera->lock);
    return 1;
}

extern "C" void webcam_close(Webcam *camera)
{
    if (!camera)
        return;
    __atomic_store_n(&camera->stop, 1, __ATOMIC_RELEASE);
    if (camera->frame)
        pthread_join(camera->thread, NULL);
    if (camera->fd >= 0) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(camera->fd, VIDIOC_STREAMOFF, &type);
        for (int i = 0; i < camera->buf_count; i++) {
            if (camera->bufs[i].start && camera->bufs[i].start != MAP_FAILED)
                munmap(camera->bufs[i].start, camera->bufs[i].length);
        }
        close(camera->fd);
    }
    free(camera->frame);
    pthread_mutex_destroy(&camera->lock);
    pthread_cond_destroy(&camera->cond);
    free(camera);
}
