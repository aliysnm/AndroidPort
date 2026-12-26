#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <jpeglib.h>
#include <png.h>
#include <zlib.h>
#include "boot_animation.h"
#include "view.h"

typedef struct {
    char name[256];
    uint16_t method;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t offset;
} ZipEntry;

typedef struct {
    int count;
    int pause;
    int play_until_complete;
    uint32_t bg_color;
    int *frames;
    int frame_count;
} Part;

static unsigned char *zip_data = NULL;
static size_t zip_size = 0;
static ZipEntry *entries = NULL;
static int entry_count = 0;
static Part parts[32];
static int part_count = 0;
static int anim_w = 0;
static int anim_h = 0;
static double anim_fps = 30.0;
static uint32_t bg_pixel = 0xff000000u;
static uint32_t *cur_pixels = NULL;
static int cur_w = 0;
static int cur_h = 0;
static int cur_entry = -1;

static uint16_t le16(const unsigned char *p)
{
    return (uint16_t) (p[0] | ((uint16_t) p[1] << 8));
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static unsigned char *extract_entry(const ZipEntry *e, size_t *out_size)
{
    uint16_t nlen, elen;
    size_t data_off;
    unsigned char *buf;
    if (e->offset + 30 > zip_size || le32(zip_data + e->offset) != 0x04034b50u)
        return NULL;
    nlen = le16(zip_data + e->offset + 26);
    elen = le16(zip_data + e->offset + 28);
    data_off = e->offset + 30 + nlen + elen;
    if (data_off + e->comp_size > zip_size)
        return NULL;
    buf = (unsigned char *) malloc(e->uncomp_size + 1);
    if (!buf)
        return NULL;
    if (e->method == 0) {
        memcpy(buf, zip_data + data_off, e->uncomp_size);
    } else if (e->method == 8) {
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        zs.next_in = zip_data + data_off;
        zs.avail_in = e->comp_size;
        zs.next_out = buf;
        zs.avail_out = e->uncomp_size;
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK || inflate(&zs, Z_FINISH) != Z_STREAM_END) {
            inflateEnd(&zs);
            free(buf);
            return NULL;
        }
        inflateEnd(&zs);
    } else {
        free(buf);
        return NULL;
    }
    buf[e->uncomp_size] = 0;
    *out_size = e->uncomp_size;
    return buf;
}

typedef struct {
    const unsigned char *data;
    size_t size;
    size_t pos;
} PngMem;

static void png_mem_read(png_structp png, png_bytep dst, png_size_t len)
{
    PngMem *m = (PngMem *) png_get_io_ptr(png);
    if (m->pos + len > m->size)
        png_error(png, "eof");
    memcpy(dst, m->data + m->pos, len);
    m->pos += len;
}

static int decode_png_mem(const unsigned char *data, size_t size, uint32_t **out_px, int *out_w, int *out_h)
{
    PngMem mem = { data, size, 0 };
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    png_bytep *rows;
    uint32_t *px;
    int w, h, y, x;
    if (!png || !info || setjmp(png_jmpbuf(png))) {
        if (png)
            png_destroy_read_struct(&png, info ? &info : NULL, NULL);
        return 0;
    }
    png_set_read_fn(png, &mem, png_mem_read);
    png_read_info(png, info);
    w = (int) png_get_image_width(png, info);
    h = (int) png_get_image_height(png, info);
    png_set_expand(png);
    png_set_strip_16(png);
    png_set_gray_to_rgb(png);
    png_set_add_alpha(png, 0xff, PNG_FILLER_AFTER);
    png_read_update_info(png, info);
    px = (uint32_t *) calloc((size_t) w * (size_t) h, sizeof(uint32_t));
    rows = (png_bytep *) malloc((size_t) h * sizeof(png_bytep));
    if (!px || !rows) {
        free(px);
        free(rows);
        png_destroy_read_struct(&png, &info, NULL);
        return 0;
    }
    for (y = 0; y < h; y++)
        rows[y] = (png_bytep) (px + (size_t) y * (size_t) w);
    png_read_image(png, rows);
    png_destroy_read_struct(&png, &info, NULL);
    free(rows);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t p = px[y * w + x];
            uint32_t r = p & 0xff;
            uint32_t g = (p >> 8) & 0xff;
            uint32_t b = (p >> 16) & 0xff;
            uint32_t a = (p >> 24) & 0xff;
            r = (r * a + 127) / 255;
            g = (g * a + 127) / 255;
            b = (b * a + 127) / 255;
            px[y * w + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    *out_px = px;
    *out_w = w;
    *out_h = h;
    return 1;
}

struct JpgErr {
    struct jpeg_error_mgr pub;
    jmp_buf env;
};

static void jpg_exit(j_common_ptr cinfo)
{
    struct JpgErr *err = (struct JpgErr *) cinfo->err;
    longjmp(err->env, 1);
}

static int decode_jpeg_mem(const unsigned char *data, size_t size, uint32_t **out_px, int *out_w, int *out_h)
{
    struct jpeg_decompress_struct cinfo;
    struct JpgErr jerr;
    unsigned char *row;
    uint32_t *px;
    int w, h, y, x;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpg_exit;
    if (setjmp(jerr.env)) {
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *) data, (unsigned long) size);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);
    w = (int) cinfo.output_width;
    h = (int) cinfo.output_height;
    px = (uint32_t *) malloc((size_t) w * (size_t) h * 4);
    row = (unsigned char *) malloc((size_t) w * 3);
    if (!px || !row) {
        free(px);
        free(row);
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }
    for (y = 0; y < h; y++) {
        JSAMPROW ptr = row;
        jpeg_read_scanlines(&cinfo, &ptr, 1);
        for (x = 0; x < w; x++)
            px[y * w + x] = 0xff000000u | ((uint32_t) row[3 * x] << 16) | ((uint32_t) row[3 * x + 1] << 8) | row[3 * x + 2];
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    free(row);
    *out_px = px;
    *out_w = w;
    *out_h = h;
    return 1;
}

static int cmp_entry_idx(const void *a, const void *b)
{
    return strcmp(entries[*(const int *) a].name, entries[*(const int *) b].name);
}

static int open_zip(const char *path)
{
    FILE *f = fopen(path, "rb");
    long sz;
    size_t i, eocd = 0, cd_off;
    uint16_t count;
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 22 || sz > 64 * 1024 * 1024) {
        fclose(f);
        return 0;
    }
    zip_data = (unsigned char *) malloc((size_t) sz);
    if (!zip_data || fread(zip_data, 1, (size_t) sz, f) != (size_t) sz) {
        free(zip_data);
        zip_data = NULL;
        fclose(f);
        return 0;
    }
    fclose(f);
    zip_size = (size_t) sz;
    for (i = zip_size - 22; i + 22 > 0; i--) {
        if (le32(zip_data + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
        if (i == 0 || zip_size - i > 65560)
            break;
    }
    if (!eocd)
        return 0;
    count = le16(zip_data + eocd + 10);
    cd_off = le32(zip_data + eocd + 16);
    entries = (ZipEntry *) calloc(count, sizeof(ZipEntry));
    if (!entries)
        return 0;
    for (i = 0; i < count && cd_off + 46 <= zip_size; i++) {
        uint16_t nlen = le16(zip_data + cd_off + 28);
        uint16_t elen = le16(zip_data + cd_off + 30);
        uint16_t clen = le16(zip_data + cd_off + 32);
        size_t copy = nlen < sizeof(entries[i].name) - 1 ? nlen : sizeof(entries[i].name) - 1;
        if (le32(zip_data + cd_off) != 0x02014b50u)
            break;
        memcpy(entries[entry_count].name, zip_data + cd_off + 46, copy);
        entries[entry_count].name[copy] = 0;
        entries[entry_count].method = le16(zip_data + cd_off + 10);
        entries[entry_count].comp_size = le32(zip_data + cd_off + 20);
        entries[entry_count].uncomp_size = le32(zip_data + cd_off + 24);
        entries[entry_count].offset = le32(zip_data + cd_off + 42);
        entry_count++;
        cd_off += 46 + nlen + elen + clen;
    }
    return entry_count > 0;
}

int boot_animation_load(const char *image_root)
{
    char path[2048];
    int desc_idx = -1, i;
    unsigned char *desc;
    size_t desc_size = 0;
    char *line, *save = NULL;
    if (!image_root || !*image_root)
        return 0;
    snprintf(path, sizeof(path), "%s/data/local/bootanimation.zip", image_root);
    if (!open_zip(path)) {
        snprintf(path, sizeof(path), "%s/system/media/bootanimation.zip", image_root);
        if (!open_zip(path))
            return 0;
    }
    for (i = 0; i < entry_count; i++) {
        if (!strcmp(entries[i].name, "desc.txt")) {
            desc_idx = i;
            break;
        }
    }
    if (desc_idx < 0)
        return 0;
    desc = extract_entry(&entries[desc_idx], &desc_size);
    if (!desc)
        return 0;
    line = strtok_r((char *) desc, "\r\n", &save);
    if (line) {
        int fps = 30;
        if (sscanf(line, "%d %d %d", &anim_w, &anim_h, &fps) >= 3) {
            if (fps < 1) fps = 1;
            if (fps > 60) fps = 60;
            anim_fps = (double) fps;
        }
    }
    while ((line = strtok_r(NULL, "\r\n", &save)) != NULL && part_count < 32) {
        char kind = 0;
        int cnt = 0, pause = 0;
        char dir[128] = "";
        char hex[16] = "";
        int fields = sscanf(line, "%c %d %d %127s %15s", &kind, &cnt, &pause, dir, hex);
        if (fields >= 4 && (kind == 'p' || kind == 'c')) {
            Part *pt = &parts[part_count];
            char prefix[140];
            size_t plen;
            int found = 0;
            pt->count = cnt;
            pt->pause = pause;
            pt->play_until_complete = (kind == 'c');
            pt->bg_color = 0xff000000u;
            if (fields >= 5 && hex[0] == '#' && strlen(hex) == 7) {
                unsigned int rgb = (unsigned int) strtoul(hex + 1, NULL, 16);
                pt->bg_color = 0xff000000u | rgb;
            }
            snprintf(prefix, sizeof(prefix), "%s/", dir);
            plen = strlen(prefix);
            pt->frames = (int *) malloc((size_t) entry_count * sizeof(int));
            for (i = 0; i < entry_count; i++) {
                size_t elen = strlen(entries[i].name);
                if (!strncmp(entries[i].name, prefix, plen) && elen > plen && entries[i].name[elen - 1] != '/')
                    pt->frames[found++] = i;
            }
            if (found > 0) {
                qsort(pt->frames, (size_t) found, sizeof(int), cmp_entry_idx);
                pt->frame_count = found;
                part_count++;
            } else {
                free(pt->frames);
                pt->frames = NULL;
            }
        }
    }
    free(desc);
    return part_count > 0 && anim_w > 0 && anim_h > 0;
}

static int select_frame(double seconds, uint32_t *out_bg)
{
    long long step = (long long) (seconds * anim_fps);
    int i;
    if (step < 0)
        step = 0;
    for (i = 0; i < part_count; i++) {
        Part *pt = &parts[i];
        long long span = (long long) pt->frame_count + pt->pause;
        if (span <= 0)
            continue;
        if (pt->count == 0) {
            long long pos = step % span;
            *out_bg = pt->bg_color;
            return pt->frames[pos < pt->frame_count ? pos : pt->frame_count - 1];
        }
        if (step < span * pt->count) {
            long long pos = step % span;
            *out_bg = pt->bg_color;
            return pt->frames[pos < pt->frame_count ? pos : pt->frame_count - 1];
        }
        step -= span * pt->count;
    }
    if (part_count > 0) {
        Part *last = &parts[part_count - 1];
        *out_bg = last->bg_color;
        return last->frames[last->frame_count - 1];
    }
    return -1;
}

int boot_animation_frame(int width, int height, double seconds, GpuLayer *layers)
{
    uint32_t bg = 0xff000000u;
    int idx = select_frame(seconds, &bg);
    View v;
    if (idx < 0)
        return 0;
    if (idx != cur_entry) {
        size_t sz = 0;
        unsigned char *raw = extract_entry(&entries[idx], &sz);
        if (raw) {
            uint32_t *px = NULL;
            int w = 0, h = 0;
            int ok = (sz >= 8 && !memcmp(raw, "\x89PNG", 4)) ? decode_png_mem(raw, sz, &px, &w, &h)
                                                             : decode_jpeg_mem(raw, sz, &px, &w, &h);
            free(raw);
            if (ok) {
                free(cur_pixels);
                cur_pixels = px;
                cur_w = w;
                cur_h = h;
                cur_entry = idx;
            }
        }
    }
    if (!cur_pixels)
        return 0;
    bg_pixel = bg;
    v = view_fit(anim_w, anim_h, width, height);
    memset(&layers[0], 0, sizeof(GpuLayer));
    layers[0].layer = BOOT_ANIMATION_BACKGROUND;
    layers[0].pixels = &bg_pixel;
    layers[0].width = 1;
    layers[0].height = 1;
    layers[0].stride = 1;
    layers[0].format = GPU_FORMAT_BGRA;
    layers[0].left = 0.0f;
    layers[0].top = 0.0f;
    layers[0].right = (float) width;
    layers[0].bottom = (float) height;
    layers[0].u1 = 1.0f;
    layers[0].v1 = 1.0f;
    layers[0].alpha = 1.0f;
    layers[0].opaque = 1;

    memset(&layers[1], 0, sizeof(GpuLayer));
    layers[1].layer = BOOT_ANIMATION_FRAME;
    layers[1].pixels = cur_pixels;
    layers[1].width = cur_w;
    layers[1].height = cur_h;
    layers[1].stride = cur_w;
    layers[1].format = GPU_FORMAT_BGRA;
    layers[1].changed = 1;
    layers[1].left = v.left;
    layers[1].top = v.top;
    layers[1].right = v.left + (float) anim_w * v.scale;
    layers[1].bottom = v.top + (float) anim_h * v.scale;
    layers[1].u1 = 1.0f;
    layers[1].v1 = 1.0f;
    layers[1].alpha = 1.0f;
    return 2;
}

int boot_animation_busy(double seconds)
{
    long long step = (long long) (seconds * anim_fps);
    int i;
    for (i = 0; i < part_count; i++) {
        Part *pt = &parts[i];
        long long span = (long long) pt->frame_count + pt->pause;
        if (pt->count == 0)
            return 0;
        if (step < span * pt->count)
            return pt->play_until_complete;
        step -= span * pt->count;
    }
    return 0;
}

double boot_animation_fps(void)
{
    return anim_fps;
}
