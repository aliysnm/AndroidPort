#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <math.h>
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

static Image mask;
static Image shine;
static int animated;

static int decode(IWICImagingFactory *factory, const char *root, const char *name, Image *image)
{
    char path[MAX_PATH * 2];
    wchar_t wide[MAX_PATH * 2];
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    UINT width = 0, height = 0;
    int loaded = 0;
    snprintf(path, sizeof(path), "%s\\system\\media\\%s", root, name);
    if (!MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH * 2))
        return 0;
    if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(factory, wide, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))
        && SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame))
        && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(factory, &converter))
        && SUCCEEDED(IWICFormatConverter_Initialize(converter, (IWICBitmapSource *) frame, &GUID_WICPixelFormat32bppPBGRA,
                                                    WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))
        && SUCCEEDED(IWICFormatConverter_GetSize(converter, &width, &height))
        && width > 0 && height > 0 && width <= 2048 && height <= 2048) {
        image->pixels = (uint32_t *) malloc((size_t) width * height * 4);
        if (image->pixels && SUCCEEDED(IWICFormatConverter_CopyPixels(converter, NULL, width * 4, width * height * 4, (BYTE *) image->pixels))) {
            image->width = (int) width;
            image->height = (int) height;
            loaded = 1;
        }
    }
    if (converter)
        IWICFormatConverter_Release(converter);
    if (frame)
        IWICBitmapFrameDecode_Release(frame);
    if (decoder)
        IWICBitmapDecoder_Release(decoder);
    return loaded;
}

int boot_logo_load(const char *image_root)
{
    IWICImagingFactory *factory = NULL;
    int loaded;
    if (!image_root)
        return 0;
    animated = boot_animation_load(image_root);
    if (animated)
        return 1;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **) &factory)))
        return 0;
    loaded = decode(factory, image_root, "android-logo-mask.png", &mask) && decode(factory, image_root, "android-logo-shine.png", &shine);
    IWICImagingFactory_Release(factory);
    return loaded;
}

static void place(const Image *image, uint32_t id, int x, int y, int clip_left, int clip_right, GpuLayer *layer)
{
    int left = x > clip_left ? x : clip_left;
    int right = x + image->width < clip_right ? x + image->width : clip_right;
    int visible = image->height < mask.height ? image->height : mask.height;
    memset(layer, 0, sizeof(*layer));
    layer->layer = id;
    layer->pixels = image->pixels;
    layer->width = image->width;
    layer->height = image->height;
    layer->stride = image->width;
    layer->format = GPU_FORMAT_BGRA;
    layer->left = (float) left;
    layer->top = (float) y;
    layer->right = (float) right;
    layer->bottom = (float) (y + visible);
    layer->u0 = (float) (left - x) / image->width;
    layer->u1 = (float) (right - x) / image->width;
    layer->v1 = (float) visible / image->height;
    layer->alpha = 1;
}

int boot_logo_busy(double seconds)
{
    return animated && boot_animation_busy(seconds);
}

double boot_logo_fps(void)
{
    return animated ? boot_animation_fps() : 12;
}

int boot_logo_frame(int width, int height, double seconds, GpuLayer *layers)
{
    int x, y, offset;
    double turns;
    int count = 0;
    int i;
    if (animated)
        return boot_animation_frame(width, height, seconds, layers);
    x = (width - mask.width) / 2;
    y = (height - mask.height) / 2;
    turns = seconds * 240.0 / shine.width;
    offset = (int) ((1.0 - (turns - floor(turns))) * shine.width);
    for (i = 0; i < 2; i++) {
        int start = x - offset + i * shine.width;
        if (start < x + mask.width && start + shine.width > x)
            place(&shine, BOOT_LOGO_SHINE, start, y, x, x + mask.width, &layers[count++]);
    }
    place(&mask, BOOT_LOGO_MASK, x, y, x, x + mask.width, &layers[count++]);
    return count;
}
