#ifndef COMPAT_SCHED_H
#define COMPAT_SCHED_H

#include_next <sched.h>

#define CLONE_NEWNS 0x00020000
#define CLONE_NEWNET 0x40000000

#endif
