#include <math.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "boot_animation.h"
#include "boot_logo.h"

typedef struct {
    uint32_t *pixels;
    int width;
    int height;
} Image;

static Image mask_img;
static Image shine_img;
static int using_zip = 0;

static int load_png_file(const char *path, Image *out)
{
    FILE *f = fopen(path, "rb");
    png_structp png;
    png_infop info;
    png_bytep *rows;
    int w, h, y, x;
    if (!f)
        return 0;
    png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info || setjmp(png_jmpbuf(png))) {
        if (png)
            png_destroy_read_struct(&png, info ? &info : NULL, NULL);
        fclose(f);
        return 0;
    }
    png_init_io(png, f);
    png_read_info(png, info);
    w = (int) png_get_image_width(png, info);
    h = (int) png_get_image_height(png, info);
    png_set_expand(png);
    png_set_strip_16(png);
    png_set_gray_to_rgb(png);
    png_set_add_alpha(png, 0xff, PNG_FILLER_AFTER);
    png_read_update_info(png, info);
    out->pixels = (uint32_t *) calloc((size_t) w * (size_t) h, sizeof(uint32_t));
    rows = (png_bytep *) malloc((size_t) h * sizeof(png_bytep));
    if (!out->pixels || !rows) {
        free(out->pixels);
        free(rows);
        out->pixels = NULL;
        png_destroy_read_struct(&png, &info, NULL);
        fclose(f);
        return 0;
    }
    for (y = 0; y < h; y++)
        rows[y] = (png_bytep) (out->pixels + (size_t) y * (size_t) w);
    png_read_image(png, rows);
    png_destroy_read_struct(&png, &info, NULL);
    free(rows);
    fclose(f);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t p = out->pixels[y * w + x];
            uint32_t r = p & 0xff;
            uint32_t g = (p >> 8) & 0xff;
            uint32_t b = (p >> 16) & 0xff;
            uint32_t a = (p >> 24) & 0xff;
            r = (r * a + 127) / 255;
            g = (g * a + 127) / 255;
            b = (b * a + 127) / 255;
            out->pixels[y * w + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    out->width = w;
    out->height = h;
    return 1;
}

int boot_logo_load(const char *image_root)
{
    char mask_path[2048];
    char shine_path[2048];
    if (!image_root || !*image_root)
        return 0;
    if (boot_animation_load(image_root)) {
        using_zip = 1;
        return 1;
    }
    snprintf(mask_path, sizeof(mask_path), "%s/system/media/android-logo-mask.png", image_root);
    snprintf(shine_path, sizeof(shine_path), "%s/system/media/android-logo-shine.png", image_root);
    if (!load_png_file(mask_path, &mask_img) || !load_png_file(shine_path, &shine_img)) {
        free(mask_img.pixels);
        free(shine_img.pixels);
        mask_img.pixels = NULL;
        shine_img.pixels = NULL;
        return 0;
    }
    using_zip = 0;
    return 1;
}

int boot_logo_frame(int width, int height, double seconds, GpuLayer *layers)
{
    float left, top, right, bottom, shift, split;
    int count = 0;
    if (using_zip)
        return boot_animation_frame(width, height, seconds, layers);
    if (!mask_img.pixels || !shine_img.pixels)
        return 0;
    left = (float) (width - mask_img.width) * 0.5f;
    top = (float) (height - mask_img.height) * 0.5f;
    right = left + (float) mask_img.width;
    bottom = top + (float) mask_img.height;
    shift = (float) fmod(seconds * 120.0, (double) shine_img.width) / (float) shine_img.width;
    split = left + (1.0f - shift) * (float) mask_img.width;

    memset(&layers[count], 0, sizeof(GpuLayer));
    layers[count].layer = BOOT_LOGO_SHINE;
    layers[count].pixels = shine_img.pixels;
    layers[count].width = shine_img.width;
    layers[count].height = shine_img.height;
    layers[count].stride = shine_img.width;
    layers[count].format = GPU_FORMAT_BGRA;
    layers[count].left = left;
    layers[count].top = top;
    layers[count].right = split;
    layers[count].bottom = bottom;
    layers[count].u0 = shift;
    layers[count].v0 = 0.0f;
    layers[count].u1 = 1.0f;
    layers[count].v1 = 1.0f;
    layers[count].alpha = 1.0f;
    count++;

    if (shift > 0.0f) {
        memset(&layers[count], 0, sizeof(GpuLayer));
        layers[count].layer = BOOT_LOGO_SHINE;
        layers[count].pixels = shine_img.pixels;
        layers[count].width = shine_img.width;
        layers[count].height = shine_img.height;
        layers[count].stride = shine_img.width;
        layers[count].format = GPU_FORMAT_BGRA;
        layers[count].left = split;
        layers[count].top = top;
        layers[count].right = right;
        layers[count].bottom = bottom;
        layers[count].u0 = 0.0f;
        layers[count].v0 = 0.0f;
        layers[count].u1 = shift;
        layers[count].v1 = 1.0f;
        layers[count].alpha = 1.0f;
        count++;
    }

    memset(&layers[count], 0, sizeof(GpuLayer));
    layers[count].layer = BOOT_LOGO_MASK;
    layers[count].pixels = mask_img.pixels;
    layers[count].width = mask_img.width;
    layers[count].height = mask_img.height;
    layers[count].stride = mask_img.width;
    layers[count].format = GPU_FORMAT_BGRA;
    layers[count].left = left;
    layers[count].top = top;
    layers[count].right = right;
    layers[count].bottom = bottom;
    layers[count].u0 = 0.0f;
    layers[count].v0 = 0.0f;
    layers[count].u1 = 1.0f;
    layers[count].v1 = 1.0f;
    layers[count].alpha = 1.0f;
    count++;
    return count;
}

int boot_logo_busy(double seconds)
{
    return using_zip ? boot_animation_busy(seconds) : 0;
}

double boot_logo_fps(void)
{
    return using_zip ? boot_animation_fps() : 12.0;
}
