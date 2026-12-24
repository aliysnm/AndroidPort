#ifndef ANDROIDPORT_TAGS_H
#define ANDROIDPORT_TAGS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*TagSink)(void *context, const char *name, const char *value);

void tags_parse(const uint8_t *data, size_t size, TagSink sink, void *context);

#ifdef __cplusplus
}
#endif

#endif
