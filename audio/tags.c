#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "tags.h"

#define VALUE_LIMIT 1024

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static uint64_t le64(const uint8_t *p)
{
    return le32(p) | ((uint64_t) le32(p + 4) << 32);
}

static void emit_number(TagSink sink, void *context, const char *name, uint64_t number)
{
    char text[24];
    snprintf(text, sizeof(text), "%llu", (unsigned long long) number);
    sink(context, name, text);
}

static void emit_text(TagSink sink, void *context, const char *name, const uint8_t *value, size_t length)
{
    char text[VALUE_LIMIT];
    if (length >= sizeof(text))
        length = sizeof(text) - 1;
    memcpy(text, value, length);
    text[length] = 0;
    if (text[0])
        sink(context, name, text);
}

static size_t ogg_packet(const uint8_t *data, size_t size, int index, uint8_t *packet, size_t capacity)
{
    size_t offset = 0, length = 0;
    int current = 0;
    while (offset + 27 <= size && !memcmp(data + offset, "OggS", 4)) {
        int segments = data[offset + 26], i;
        size_t body = offset + 27 + segments;
        if (body > size)
            break;
        for (i = 0; i < segments; i++) {
            size_t piece = data[offset + 27 + i];
            if (body + piece > size)
                return 0;
            if (current == index) {
                if (length + piece > capacity)
                    return length;
                memcpy(packet + length, data + body, piece);
                length += piece;
            }
            body += piece;
            if (piece < 255) {
                if (current == index)
                    return length;
                current++;
            }
        }
        offset = body;
    }
    return 0;
}

static void vorbis_comments(const uint8_t *packet, size_t size, TagSink sink, void *context)
{
    static const struct { const char *field; const char *name; } fields[] = {
        { "TITLE", "title" }, { "ARTIST", "artist" }, { "ALBUM", "album" }, { "ALBUMARTIST", "albumartist" },
        { "COMPOSER", "composer" }, { "GENRE", "genre" }, { "DATE", "year" }, { "TRACKNUMBER", "tracknumber" },
        { "ANDROID_LOOP", "android_loop" }
    };
    size_t offset = 7;
    uint32_t count, i;
    unsigned int j;
    if (size < 15 || memcmp(packet, "\3vorbis", 7))
        return;
    offset += 4 + (size_t) le32(packet + offset);
    if (offset + 4 > size)
        return;
    count = le32(packet + offset);
    offset += 4;
    for (i = 0; i < count && offset + 4 <= size; i++) {
        size_t length = le32(packet + offset);
        const uint8_t *entry = packet + offset + 4;
        offset += 4 + length;
        if (offset > size)
            return;
        for (j = 0; j < sizeof(fields) / sizeof(fields[0]); j++) {
            size_t n = strlen(fields[j].field);
            if (length > n && entry[n] == '=' && !strncasecmp((const char *) entry, fields[j].field, n))
                emit_text(sink, context, fields[j].name, entry + n + 1, length - n - 1);
        }
    }
}

static void ogg_tags(const uint8_t *data, size_t size, TagSink sink, void *context)
{
    size_t capacity = size < 262144 ? size : 262144;
    uint8_t *packet = (uint8_t *) malloc(capacity);
    size_t length, offset;
    uint32_t rate = 0;
    if (!packet)
        return;
    length = ogg_packet(data, size, 0, packet, capacity);
    if (length >= 16 && !memcmp(packet, "\1vorbis", 7))
        rate = le32(packet + 12);
    length = ogg_packet(data, size, 1, packet, capacity);
    vorbis_comments(packet, length, sink, context);
    free(packet);
    if (!rate || size < 27)
        return;
    for (offset = size - 27; offset > 0; offset--) {
        if (!memcmp(data + offset, "OggS", 4)) {
            emit_number(sink, context, "duration", le64(data + offset + 6) * 1000 / rate);
            break;
        }
    }
}

static size_t put_utf8(char *text, size_t length, uint32_t c)
{
    if (length + 5 >= VALUE_LIMIT)
        return length;
    if (c < 0x80) {
        text[length++] = (char) c;
    } else if (c < 0x800) {
        text[length++] = (char) (0xc0 | (c >> 6));
        text[length++] = (char) (0x80 | (c & 63));
    } else if (c < 0x10000) {
        text[length++] = (char) (0xe0 | (c >> 12));
        text[length++] = (char) (0x80 | ((c >> 6) & 63));
        text[length++] = (char) (0x80 | (c & 63));
    } else {
        text[length++] = (char) (0xf0 | (c >> 18));
        text[length++] = (char) (0x80 | ((c >> 12) & 63));
        text[length++] = (char) (0x80 | ((c >> 6) & 63));
        text[length++] = (char) (0x80 | (c & 63));
    }
    return length;
}

static void id3_text(TagSink sink, void *context, const char *name, const uint8_t *value, size_t size)
{
    char text[VALUE_LIMIT];
    size_t length = 0, i;
    int encoding, big = 0;
    if (size < 2)
        return;
    encoding = value[0];
    value++;
    size--;
    if (encoding == 3) {
        emit_text(sink, context, name, value, size);
        return;
    }
    if (encoding == 0) {
        for (i = 0; i < size && value[i]; i++)
            length = put_utf8(text, length, value[i]);
    } else {
        if (encoding == 2)
            big = 1;
        if (size >= 2 && value[0] == 0xfe && value[1] == 0xff) {
            big = 1;
            value += 2;
            size -= 2;
        } else if (size >= 2 && value[0] == 0xff && value[1] == 0xfe) {
            value += 2;
            size -= 2;
        }
        for (i = 0; i + 1 < size; i += 2) {
            uint32_t c = big ? (value[i] << 8) | value[i + 1] : (value[i + 1] << 8) | value[i];
            if (!c)
                break;
            if (c >= 0xd800 && c < 0xdc00 && i + 3 < size) {
                uint32_t low = big ? (value[i + 2] << 8) | value[i + 3] : (value[i + 3] << 8) | value[i + 2];
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                i += 2;
            }
            length = put_utf8(text, length, c);
        }
    }
    text[length] = 0;
    if (length)
        sink(context, name, text);
}

static size_t id3_tags(const uint8_t *data, size_t size, TagSink sink, void *context)
{
    static const struct { const char *frame; const char *name; } frames[] = {
        { "TIT2", "title" }, { "TPE1", "artist" }, { "TALB", "album" }, { "TPE2", "albumartist" },
        { "TCOM", "composer" }, { "TCON", "genre" }, { "TYER", "year" }, { "TDRC", "year" }, { "TRCK", "tracknumber" }
    };
    size_t total, offset = 10;
    int version;
    unsigned int i;
    if (size < 10 || memcmp(data, "ID3", 3))
        return 0;
    version = data[3];
    total = 10 + (((size_t) (data[6] & 127) << 21) | ((data[7] & 127) << 14) | ((data[8] & 127) << 7) | (data[9] & 127));
    if (total > size)
        total = size;
    while (version >= 3 && offset + 10 <= total && data[offset]) {
        size_t length = version == 4
            ? ((size_t) (data[offset + 4] & 127) << 21) | ((data[offset + 5] & 127) << 14) | ((data[offset + 6] & 127) << 7)
                | (data[offset + 7] & 127)
            : be32(data + offset + 4);
        if (length > total - offset - 10)
            break;
        for (i = 0; i < sizeof(frames) / sizeof(frames[0]); i++) {
            if (!memcmp(data + offset, frames[i].frame, 4))
                id3_text(sink, context, frames[i].name, data + offset + 10, length);
        }
        offset += 10 + length;
    }
    return total;
}

static void mp3_duration(const uint8_t *data, size_t size, size_t start, TagSink sink, void *context)
{
    static const int bitrates1[] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
    static const int bitrates2[] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
    static const int rates[] = { 44100, 48000, 32000, 0 };
    size_t offset;
    for (offset = start; offset + 200 < size && offset < start + 65536; offset++) {
        int version, layer, bitrate, rate, mono, samples;
        size_t side;
        if (data[offset] != 0xff || (data[offset + 1] & 0xe0) != 0xe0)
            continue;
        version = (data[offset + 1] >> 3) & 3;
        layer = (data[offset + 1] >> 1) & 3;
        if (version == 1 || layer != 1)
            continue;
        bitrate = (version == 3 ? bitrates1 : bitrates2)[data[offset + 2] >> 4];
        rate = rates[(data[offset + 2] >> 2) & 3] >> (version == 3 ? 0 : (version == 2 ? 1 : 2));
        if (!bitrate || !rate)
            continue;
        mono = (data[offset + 3] >> 6) == 3;
        samples = version == 3 ? 1152 : 576;
        side = version == 3 ? (mono ? 17 : 32) : (mono ? 9 : 17);
        if ((!memcmp(data + offset + 4 + side, "Xing", 4) || !memcmp(data + offset + 4 + side, "Info", 4))
            && (data[offset + 4 + side + 7] & 1))
            emit_number(sink, context, "duration", (uint64_t) be32(data + offset + 4 + side + 8) * samples * 1000 / rate);
        else
            emit_number(sink, context, "duration", (uint64_t) (size - offset) * 8 / bitrate);
        return;
    }
}

static void wav_duration(const uint8_t *data, size_t size, TagSink sink, void *context)
{
    size_t offset = 12;
    uint32_t byte_rate = 0;
    while (offset + 8 <= size) {
        uint32_t length = le32(data + offset + 4);
        if (!memcmp(data + offset, "fmt ", 4) && offset + 20 <= size)
            byte_rate = le32(data + offset + 16);
        if (!memcmp(data + offset, "data", 4)) {
            if (byte_rate)
                emit_number(sink, context, "duration", (uint64_t) length * 1000 / byte_rate);
            return;
        }
        offset += 8 + (size_t) length + (length & 1);
    }
}

static void mp4_boxes(const uint8_t *data, size_t size, TagSink sink, void *context)
{
    size_t offset = 0;
    while (offset + 8 <= size) {
        uint64_t length = be32(data + offset);
        size_t header = 8;
        const uint8_t *type = data + offset + 4;
        if (length == 1 && offset + 16 <= size) {
            length = ((uint64_t) be32(data + offset + 8) << 32) | be32(data + offset + 12);
            header = 16;
        } else if (!length) {
            length = size - offset;
        }
        if (length < header || length > size - offset)
            return;
        if (!memcmp(type, "moov", 4)) {
            mp4_boxes(data + offset + header, (size_t) length - header, sink, context);
        } else if (!memcmp(type, "mvhd", 4) && length >= header + 32) {
            const uint8_t *body = data + offset + header;
            uint32_t scale = body[0] == 1 ? be32(body + 20) : be32(body + 12);
            uint64_t duration = body[0] == 1 ? ((uint64_t) be32(body + 24) << 32) | be32(body + 28) : be32(body + 16);
            if (scale)
                emit_number(sink, context, "duration", duration * 1000 / scale);
        }
        offset += (size_t) length;
    }
}

void tags_parse(const uint8_t *data, size_t size, TagSink sink, void *context)
{
    if (size < 16)
        return;
    if (!memcmp(data, "OggS", 4)) {
        ogg_tags(data, size, sink, context);
    } else if (!memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WAVE", 4)) {
        wav_duration(data, size, sink, context);
    } else if (!memcmp(data + 4, "ftyp", 4)) {
        mp4_boxes(data, size, sink, context);
    } else {
        size_t start = id3_tags(data, size, sink, context);
        if (start || (data[0] == 0xff && (data[1] & 0xe0) == 0xe0))
            mp3_duration(data, size, start, sink, context);
    }
}
