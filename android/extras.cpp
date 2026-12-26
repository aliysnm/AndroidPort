#include <errno.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <jni.h>
#include <gui/IGraphicBufferProducer.h>
#include <utils/AndroidThreads.h>

namespace android {

sp<IGraphicBufferProducer> SurfaceTexture_getProducer(JNIEnv* env, jobject thiz)
{
    (void) env;
    (void) thiz;
    return NULL;
}

}

extern "C" void get_malloc_leak_info(uint8_t** info, size_t* overallSize, size_t* infoSize, size_t* totalMemory, size_t* backtraceSize)
{
    *info = NULL;
    *overallSize = 0;
    *infoSize = 0;
    *totalMemory = 0;
    *backtraceSize = 0;
}

extern "C" void free_malloc_leak_info(uint8_t* info)
{
    (void) info;
}

struct memtrack_proc;

extern "C" int dump_backtrace_to_file(pid_t tid, int fd)
{
    (void) tid;
    (void) fd;
    return -1;
}

extern "C" int memtrack_init(void)
{
    return -1;
}

extern "C" struct memtrack_proc* memtrack_proc_new(void)
{
    return NULL;
}

extern "C" void memtrack_proc_destroy(struct memtrack_proc* p)
{
    (void) p;
}

extern "C" int memtrack_proc_get(struct memtrack_proc* p, pid_t pid)
{
    (void) p;
    (void) pid;
    return -1;
}

extern "C" ssize_t memtrack_proc_graphics_pss(struct memtrack_proc* p)
{
    (void) p;
    return 0;
}

extern "C" ssize_t memtrack_proc_gl_pss(struct memtrack_proc* p)
{
    (void) p;
    return 0;
}

extern "C" ssize_t memtrack_proc_other_pss(struct memtrack_proc* p)
{
    (void) p;
    return 0;
}

extern "C" int qtaguid_tagSocket(int sockfd, int tag, uid_t uid)
{
    (void) sockfd;
    (void) tag;
    (void) uid;
    return 0;
}

extern "C" int qtaguid_untagSocket(int sockfd)
{
    (void) sockfd;
    return 0;
}

extern "C" int qtaguid_setCounterSet(int counterSetNum, uid_t uid)
{
    (void) counterSetNum;
    (void) uid;
    return 0;
}

extern "C" int qtaguid_deleteTagData(int tag, uid_t uid)
{
    (void) tag;
    (void) uid;
    return 0;
}

extern "C" int androidSetThreadPriority(pid_t tid, int prio)
{
    if (setpriority(PRIO_PROCESS, tid, prio) < 0 && errno != EACCES && errno != EPERM)
        return -1;
    return 0;
}

extern "C" int androidGetThreadPriority(pid_t tid)
{
    return getpriority(PRIO_PROCESS, tid);
}
