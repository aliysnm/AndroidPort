#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
#include <signal.h>
#include <grp.h>
#include <unistd.h>
#include <sys/capability.h>
#include <sys/mount.h>
#include <sys/personality.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <sys/wait.h>

static int unsupported(void)
{
    errno = ENOSYS;
    return -1;
}

pid_t fork(void)
{
    return unsupported();
}

pid_t vfork(void)
{
    return unsupported();
}

pid_t wait(int *status)
{
    (void) status;
    errno = ECHILD;
    return -1;
}

pid_t waitpid(pid_t pid, int *status, int options)
{
    (void) pid;
    (void) options;
    return wait(status);
}

int kill(pid_t pid, int number)
{
    HANDLE process = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD) pid);
    int retVal = 0;
    if (!process) {
        errno = ESRCH;
        return -1;
    }
    if ((number == SIGKILL || number == SIGTERM) && !TerminateProcess(process, 128 + number)) {
        errno = EPERM;
        retVal = -1;
    }
    CloseHandle(process);
    return retVal;
}

int sigaction(int number, const struct sigaction *action, struct sigaction *previous)
{
    (void) number;
    (void) action;
    if (previous)
        memset(previous, 0, sizeof(*previous));
    return 0;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *previous)
{
    (void) how;
    (void) set;
    if (previous)
        sigemptyset(previous);
    return 0;
}

int sigwait(const sigset_t *set, int *number)
{
    (void) set;
    (void) number;
    for (;;)
        SleepEx(INFINITE, TRUE);
}

int sigsuspend(const sigset_t *set)
{
    (void) set;
    SleepEx(INFINITE, TRUE);
    errno = EINTR;
    return -1;
}

static unsigned int ident(const char *itemName)
{
    const char *val = getenv(itemName);
    return val ? (unsigned int) strtoul(val, NULL, 10) : 0;
}

unsigned int getuid(void) { return ident("COMPAT_UID"); }
unsigned int geteuid(void) { return ident("COMPAT_UID"); }
unsigned int getgid(void) { return ident("COMPAT_GID"); }
unsigned int getegid(void) { return ident("COMPAT_GID"); }
int setuid(unsigned int id) { (void) id; return 0; }
int setgid(unsigned int id) { (void) id; return 0; }
int seteuid(unsigned int id) { (void) id; return 0; }
int setegid(unsigned int id) { (void) id; return 0; }
int setreuid(unsigned int real, unsigned int effective) { (void) real; (void) effective; return 0; }
int setregid(unsigned int real, unsigned int effective) { (void) real; (void) effective; return 0; }

int setresuid(unsigned int real, unsigned int effective, unsigned int saved)
{
    (void) real;
    (void) effective;
    (void) saved;
    return 0;
}

int setresgid(unsigned int real, unsigned int effective, unsigned int saved)
{
    (void) real;
    (void) effective;
    (void) saved;
    return 0;
}

int setgroups(size_t count, const unsigned int *list)
{
    (void) count;
    (void) list;
    return 0;
}

struct group *getgrnam(const char *name)
{
    (void) name;
    return NULL;
}

int setpgid(pid_t pid, pid_t group) { (void) pid; (void) group; return 0; }
pid_t getpgid(pid_t pid) { return pid ? pid : (pid_t) GetCurrentProcessId(); }
pid_t setsid(void) { return (pid_t) GetCurrentProcessId(); }
pid_t getppid(void) { return 1; }

int symlink(const char *target, const char *path)
{
    (void) target;
    (void) path;
    return unsupported();
}

int readlink(const char *path, char *buffer, size_t size)
{
    (void) path;
    (void) buffer;
    (void) size;
    errno = EINVAL;
    return -1;
}

int chroot(const char *path)
{
    (void) path;
    return unsupported();
}

unsigned int alarm(unsigned int seconds)
{
    (void) seconds;
    return 0;
}

int getpriority(int which, int who)
{
    (void) which;
    (void) who;
    return 0;
}

int setpriority(int which, int who, int priority)
{
    (void) which;
    (void) who;
    (void) priority;
    return 0;
}

int getrlimit(int resource, struct rlimit *limit)
{
    (void) resource;
    limit->rlim_cur = RLIM_INFINITY;
    limit->rlim_max = RLIM_INFINITY;
    return 0;
}

int setrlimit(int resource, const struct rlimit *limit)
{
    (void) resource;
    (void) limit;
    return 0;
}

int getrusage(int who, struct rusage *usage)
{
    (void) who;
    memset(usage, 0, sizeof(*usage));
    return 0;
}

int uname(struct utsname *information)
{
    memset(information, 0, sizeof(*information));
    strcpy(information->sysname, "Windows");
    strcpy(information->nodename, "localhost");
    strcpy(information->release, "10");
    strcpy(information->version, "1");
    strcpy(information->machine, "i686");
    return 0;
}

int personality(unsigned long value)
{
    (void) value;
    return 0;
}

int prctl(int option, ...)
{
    if (option == PR_CAPBSET_READ) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int capset(struct __user_cap_header_struct *header, const struct __user_cap_data_struct *data)
{
    (void) header;
    (void) data;
    return 0;
}

int mount(const char *source, const char *target, const char *type, unsigned long flags, const void *data)
{
    (void) source;
    (void) target;
    (void) type;
    (void) flags;
    (void) data;
    return unsupported();
}

int umount(const char *target) { (void) target; return unsupported(); }
int umount2(const char *target, int flags) { (void) target; (void) flags; return unsupported(); }
int unshare(int flags) { (void) flags; return 0; }
