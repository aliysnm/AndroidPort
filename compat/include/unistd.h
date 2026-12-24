#ifndef COMPAT_UNISTD_H
#define COMPAT_UNISTD_H

#include_next <unistd.h>

#ifndef COMPAT_UNISTD_EXTRAS
#define COMPAT_UNISTD_EXTRAS

#include <fcntl.h>
#include <sys/types.h>

#define _SC_PAGESIZE 30
#define _SC_PAGE_SIZE 30
#define _SC_NPROCESSORS_CONF 83
#define _SC_NPROCESSORS_ONLN 84

#ifdef __cplusplus
extern "C" {
#endif

static inline int pipe(int descriptors[2])
{
    return _pipe(descriptors, 65536, _O_BINARY | _O_NOINHERIT);
}

pid_t fork(void);
pid_t vfork(void);
pid_t getppid(void);
unsigned int getuid(void);
unsigned int geteuid(void);
unsigned int getgid(void);
unsigned int getegid(void);
int setuid(unsigned int id);
int setgid(unsigned int id);
int seteuid(unsigned int id);
int setegid(unsigned int id);
int setreuid(unsigned int real, unsigned int effective);
int setregid(unsigned int real, unsigned int effective);
int setresuid(unsigned int real, unsigned int effective, unsigned int saved);
int setresgid(unsigned int real, unsigned int effective, unsigned int saved);
int setgroups(size_t count, const unsigned int *list);
int setpgid(pid_t pid, pid_t group);
pid_t getpgid(pid_t pid);
pid_t setsid(void);
long sysconf(int name);
int fsync(int descriptor);
int fchmod(int descriptor, int mode);
int fdatasync(int descriptor);
int symlink(const char *target, const char *path);
int readlink(const char *path, char *buffer, size_t size);
int chown(const char *path, unsigned int owner, unsigned int group);
int fchown(int descriptor, unsigned int owner, unsigned int group);
int chroot(const char *path);
unsigned int alarm(unsigned int seconds);

#ifdef __cplusplus
}
#endif

#endif
#endif
