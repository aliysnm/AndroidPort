#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/types.h>

#include "alloc/DlMalloc.h"
#include "Common.h"

#undef _WIN32
#undef WIN32

#include "alloc/DlMalloc.cpp"
