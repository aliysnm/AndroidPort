#ifndef COMPAT_INPUT_H
#define COMPAT_INPUT_H

#include <stdint.h>

#define INPUT_PIPE "\\\\.\\pipe\\compat-entry"
#define INPUT_TOUCH 1
#define INPUT_KEYBOARD 0

typedef struct InputRecord {
    int32_t devId;
    int32_t kind;
    int32_t kod;
    int32_t val;
} InputRecord;

#endif
