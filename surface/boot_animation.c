#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "boot_animation.h"

#define PART_LIMIT 32
#define SIDE_LIMIT 4096
#define ARCHIVE_LIMIT (256u * 1024u * 1024u)

typedef struct {
    const char *name;
    unsigned int name_length;
    unsigned int method;
    size_t packed;
    size_t size;
    size_t header;
} Entry;

typedef struct {
    char type;
    int repeat;
    int pause;
    uint32_t color;
    char folder[256];
    const Entry **frames;
    int frame_count;
} Part;

static unsigned char *archive;
static size_t archive_size;
static Entry *entries;
static unsigned int entry_count;
static Part parts[PART_LIMIT];
static int part_count;
static int animation_width;
static int animation_height;
static int animation_fps;
static IWICImagingFactory *factory;
static uint32_t *pixels;
static size_t pixel_capacity;
static int pixel_width;
static int pixel_height;
static const Entry *decoded;
static uint32_t background;

static unsigned int read16(size_t at)
{
    return archive[at] | (archive[at + 1] << 8);
}

static unsigned int read32(size_t at)
{
    return read16(at) | (read16(at + 2) << 16);
}

static int read_archive(const char *path)
{
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD low, got = 0;
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    low = GetFileSize(file, NULL);
    if (low != INVALID_FILE_SIZE && low >= 22 && low <= ARCHIVE_LIMIT) {
        archive = (unsigned char *) malloc(low);
        if (archive && ReadFile(file, archive, low, &got, NULL) && got == low)
            archive_size = low;
    }
    CloseHandle(file);
    return archive_size != 0;
}

static int read_directory(void)
{
    size_t end = archive_size - 22;
    size_t stop = archive_size > 22 + 65535 ? archive_size - 22 - 65535 : 0;
    size_t at;
    unsigned int count, i;
    while (read32(end) != 0x06054b50u) {
        if (end == stop)
            return 0;
        end--;
    }
    count = read16(end + 10);
    at = read32(end + 16);
    entries = (Entry *) calloc(count ? count : 1, sizeof(Entry));
    if (!entries)
        return 0;
    for (i = 0; i < count; i++) {
        Entry *entry = &entries[entry_count];
        unsigned int name_length, skip;
        if (at > archive_size - 46 || read32(at) != 0x02014b50u)
            return 0;
        name_length = read16(at + 28);
        skip = 46 + name_length + read16(at + 30) + read16(at + 32);
        if (name_length > archive_size - at - 46)
            return 0;
        entry->name = (const char *) archive + at + 46;
        entry->name_length = name_length;
        entry->method = read16(at + 10);
        entry->packed = read32(at + 20);
        entry->size = read32(at + 24);
        entry->header = read32(at + 42);
        entry_count++;
        at += skip;
    }
    return 1;
}

static unsigned char *extract(const Entry *entry, size_t *size)
{
    size_t data;
    unsigned char *out;
    z_stream stream;
    if (!entry->size || entry->size > ARCHIVE_LIMIT || entry->header > archive_size - 30
        || read32(entry->header) != 0x04034b50u)
        return NULL;
    data = entry->header + 30 + read16(entry->header + 26) + read16(entry->header + 28);
    if (data > archive_size || entry->packed > archive_size - data)
        return NULL;
    out = (unsigned char *) malloc(entry->size + 1);
    if (!out)
        return NULL;
    if (entry->method == 0 && entry->packed == entry->size) {
        memcpy(out, archive + data, entry->size);
    } else {
        memset(&stream, 0, sizeof(stream));
        stream.next_in = archive + data;
        stream.avail_in = (uInt) entry->packed;
        stream.next_out = out;
        stream.avail_out = (uInt) entry->size;
        if (entry->method != 8 || inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
            free(out);
            return NULL;
        }
        if (inflate(&stream, Z_FINISH) != Z_STREAM_END || stream.total_out != entry->size) {
            inflateEnd(&stream);
            free(out);
            return NULL;
        }
        inflateEnd(&stream);
    }
    out[entry->size] = 0;
    *size = entry->size;
    return out;
}

static const Entry *find_entry(const char *name)
{
    size_t length = strlen(name);
    unsigned int i;
    for (i = 0; i < entry_count; i++) {
        if (entries[i].name_length == length && !memcmp(entries[i].name, name, length))
            return &entries[i];
    }
    return NULL;
}

static int compare_entries(const void *left, const void *right)
{
    const Entry *a = *(const Entry *const *) left;
    const Entry *b = *(const Entry *const *) right;
    unsigned int shorter = a->name_length < b->name_length ? a->name_length : b->name_length;
    int order = memcmp(a->name, b->name, shorter);
    return order ? order : (int) a->name_length - (int) b->name_length;
}

static void collect_frames(Part *part)
{
    size_t length = strlen(part->folder);
    unsigned int i;
    part->frames = (const Entry **) calloc(entry_count ? entry_count : 1, sizeof(Entry *));
    if (!part->frames)
        return;
    for (i = 0; i < entry_count; i++) {
        const Entry *entry = &entries[i];
        if (entry->name_length <= length + 1 || memcmp(entry->name, part->folder, length) || entry->name[length] != '/')
            continue;
        if (!entry->size || memchr(entry->name + length + 1, '/', entry->name_length - length - 1))
            continue;
        part->frames[part->frame_count++] = entry;
    }
    qsort(part->frames, part->frame_count, sizeof(Entry *), compare_entries);
}

static int parse_description(char *text)
{
    char *line = strtok(text, "\r\n");
    int frames = 0;
    for (; line; line = strtok(NULL, "\r\n")) {
        char type, folder[256], color[7] = "000000";
        int width, height, fps, repeat, pause;
        if (sscanf(line, "%d %d %d", &width, &height, &fps) == 3) {
            animation_width = width;
            animation_height = height;
            animation_fps = fps;
        } else if (sscanf(line, " %c %d %d %255s #%6s", &type, &repeat, &pause, folder, color) >= 4
                   && (type == 'p' || type == 'c') && part_count < PART_LIMIT) {
            Part *part = &parts[part_count++];
            size_t length = strlen(folder);
            while (length && folder[length - 1] == '/')
                folder[--length] = 0;
            part->type = type;
            part->repeat = repeat > 0 ? repeat : 0;
            part->pause = pause > 0 ? pause : 0;
            part->color = (uint32_t) strtoul(color, NULL, 16) & 0xffffffu;
            strcpy(part->folder, folder);
            collect_frames(part);
            frames += part->frame_count;
        }
    }
    return frames > 0 && animation_width > 0 && animation_height > 0 && animation_width <= SIDE_LIMIT
        && animation_height <= SIDE_LIMIT && animation_fps > 0;
}

static int open_archive(const char *path)
{
    const Entry *description;
    unsigned char *text = NULL;
    size_t size = 0;
    int loaded = 0;
    if (read_archive(path) && read_directory()) {
        description = find_entry("desc.txt");
        text = description ? extract(description, &size) : NULL;
        loaded = text && parse_description((char *) text);
    }
    free(text);
    if (!loaded) {
        free(entries);
        free(archive);
        entries = NULL;
        archive = NULL;
        archive_size = 0;
        entry_count = 0;
        part_count = 0;
    }
    return loaded;
}

int boot_animation_load(const char *image_root)
{
    static const char *const places[] = { "data\\local\\bootanimation.zip", "system\\media\\bootanimation.zip" };
    char path[MAX_PATH * 2];
    int i;
    if (!image_root)
        return 0;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s\\%s", image_root, places[i]);
        if (open_archive(path)) {
            if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **) &factory)))
                return 1;
            return 0;
        }
    }
    return 0;
}

static int decode_frame(const Entry *entry)
{
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    UINT width = 0, height = 0;
    size_t size = 0;
    unsigned char *data = extract(entry, &size);
    int loaded = 0;
    if (data && SUCCEEDED(IWICImagingFactory_CreateStream(factory, &stream))
        && SUCCEEDED(IWICStream_InitializeFromMemory(stream, data, (DWORD) size))
        && SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *) stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder))
        && SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame))
        && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(factory, &converter))
        && SUCCEEDED(IWICFormatConverter_Initialize(converter, (IWICBitmapSource *) frame, &GUID_WICPixelFormat32bppPBGRA,
                                                    WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))
        && SUCCEEDED(IWICFormatConverter_GetSize(converter, &width, &height))
        && width > 0 && height > 0 && width <= SIDE_LIMIT && height <= SIDE_LIMIT) {
        size_t needed = (size_t) width * height;
        if (needed > pixel_capacity) {
            free(pixels);
            pixels = (uint32_t *) malloc(needed * 4);
            pixel_capacity = pixels ? needed : 0;
        }
        if (pixels && SUCCEEDED(IWICFormatConverter_CopyPixels(converter, NULL, width * 4, (UINT) (needed * 4), (BYTE *) pixels))) {
            pixel_width = (int) width;
            pixel_height = (int) height;
            loaded = 1;
        }
    }
    if (converter)
        IWICFormatConverter_Release(converter);
    if (frame)
        IWICBitmapFrameDecode_Release(frame);
    if (decoder)
        IWICBitmapDecoder_Release(decoder);
    if (stream)
        IWICStream_Release(stream);
    free(data);
    return loaded;
}

static const Part *locate(double seconds, int *index)
{
    double units = seconds * animation_fps;
    const Part *last = NULL;
    int i;
    for (i = 0; i < part_count; i++) {
        const Part *part = &parts[i];
        double span, position;
        if (!part->frame_count)
            continue;
        last = part;
        span = (double) part->frame_count + part->pause;
        if (part->repeat && units >= span * part->repeat) {
            units -= span * part->repeat;
            continue;
        }
        position = fmod(units, span);
        *index = position < part->frame_count ? (int) position : part->frame_count - 1;
        return part;
    }
    if (last)
        *index = last->frame_count - 1;
    return last;
}

int boot_animation_busy(double seconds)
{
    double units = seconds * animation_fps;
    int i;
    for (i = 0; i < part_count; i++) {
        const Part *part = &parts[i];
        double total;
        if (!part->frame_count)
            continue;
        total = ((double) part->frame_count + part->pause) * (part->repeat ? part->repeat : 1);
        if (units < total)
            return part->type == 'c';
        if (!part->repeat)
            return 0;
        units -= total;
    }
    return 0;
}

double boot_animation_fps(void)
{
    return animation_fps > 60 ? 60 : animation_fps;
}

int boot_animation_frame(int width, int height, double seconds, GpuLayer *layers)
{
    int index = 0;
    const Part *part = locate(seconds, &index);
    GpuLayer *fill = &layers[0];
    GpuLayer *picture = &layers[1];
    double scale = 1;
    int changed = 0;
    float drawn_width, drawn_height;
    if (!part)
        return 0;
    background = 0xff000000u | part->color;
    memset(fill, 0, sizeof(*fill));
    fill->layer = BOOT_ANIMATION_BACKGROUND;
    fill->pixels = &background;
    fill->width = 1;
    fill->height = 1;
    fill->stride = 1;
    fill->format = GPU_FORMAT_BGRA;
    fill->changed = 1;
    fill->right = (float) width;
    fill->bottom = (float) height;
    fill->u1 = 1;
    fill->v1 = 1;
    fill->alpha = 1;
    if (part->frames[index] != decoded) {
        if (decode_frame(part->frames[index])) {
            decoded = part->frames[index];
            changed = 1;
        }
    }
    if (!decoded)
        return 1;
    if (width < animation_width * scale)
        scale = (double) width / animation_width;
    if (height < animation_height * scale)
        scale = (double) height / animation_height;
    drawn_width = (float) (int) (animation_width * scale);
    drawn_height = (float) (int) (animation_height * scale);
    memset(picture, 0, sizeof(*picture));
    picture->layer = BOOT_ANIMATION_FRAME;
    picture->pixels = pixels;
    picture->width = pixel_width;
    picture->height = pixel_height;
    picture->stride = pixel_width;
    picture->format = GPU_FORMAT_BGRA;
    picture->changed = changed;
    picture->left = (float) (int) ((width - drawn_width) / 2);
    picture->top = (float) (int) ((height - drawn_height) / 2);
    picture->right = picture->left + drawn_width;
    picture->bottom = picture->top + drawn_height;
    picture->u1 = 1;
    picture->v1 = 1;
    picture->alpha = 1;
    return 2;
}
