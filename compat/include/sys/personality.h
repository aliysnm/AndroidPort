#ifndef COMPAT_SYS_PERSONALITY_H
#define COMPAT_SYS_PERSONALITY_H

#define ADDR_NO_RANDOMIZE 0x0040000

#ifdef __cplusplus
extern "C" {
#endif

int personality(unsigned long value);

#ifdef __cplusplus
}
#endif

#endif
