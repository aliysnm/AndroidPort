#ifndef COMPAT_JAVA_H
#define COMPAT_JAVA_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/utsname.h>
#include <sys/capability.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>

typedef unsigned char u_char;

#ifdef __cplusplus
#undef EWOULDBLOCK
#define EWOULDBLOCK EAGAIN
#endif
#define NI_MAXHOST 1025
#define NI_MAXSERV 32
#define MAXSYMLINKS 8

#ifndef EDQUOT
#define EDQUOT 222
#endif
#ifndef EMULTIHOP
#define EMULTIHOP 223
#endif
#ifndef ESTALE
#define ESTALE 224
#endif

#ifndef SIGTRAP
#define SIGTRAP 5
#endif
#ifndef SIGALRM
#define SIGALRM 14
#endif
#ifndef SIGTSTP
#define SIGTSTP 20
#endif
#ifndef SIGTTIN
#define SIGTTIN 21
#endif
#ifndef SIGTTOU
#define SIGTTOU 22
#endif
#ifndef SIGURG
#define SIGURG 23
#endif
#ifndef SIGXCPU
#define SIGXCPU 24
#endif
#ifndef SIGXFSZ
#define SIGXFSZ 25
#endif
#ifndef SIGVTALRM
#define SIGVTALRM 26
#endif
#ifndef SIGPROF
#define SIGPROF 27
#endif
#ifndef SIGWINCH
#define SIGWINCH 28
#endif
#ifndef SIGIO
#define SIGIO 29
#endif
#ifndef SIGPWR
#define SIGPWR 30
#endif
#ifndef SIGSYS
#define SIGSYS 31
#endif
#ifndef SIGRTMIN
#define SIGRTMIN 32
#endif
#ifndef SIGRTMAX
#define SIGRTMAX 64
#endif

#ifndef O_ACCMODE
#define O_ACCMODE 3
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef F_SETOWN
#define F_SETOWN 8
#define F_GETOWN 9
#endif
#define F_GETLK64 12
#define F_SETLK64 13
#define F_SETLKW64 14
#define FIONREAD 0x541B
#ifndef F_OK
#define F_OK 0
#endif
#ifndef X_OK
#define X_OK 1
#endif
#ifndef W_OK
#define W_OK 2
#endif
#ifndef R_OK
#define R_OK 4
#endif
#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#endif

#define AF_INET6 10
#define PF_INET6 AF_INET6
#define SOCK_RAW 3

#define SO_DEBUG 1
#define SO_TYPE 3
#define SO_ERROR 4
#define SO_DONTROUTE 5
#define SO_BROADCAST 6
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_OOBINLINE 10
#define SO_LINGER 13
#define SO_PASSCRED 16
#define SO_RCVLOWAT 18
#define SO_SNDLOWAT 19
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21
#define SO_BINDTODEVICE 25

#define IPPROTO_ICMP 1
#define IPPROTO_IPV6 41
#define IPPROTO_ICMPV6 58
#define IPPROTO_RAW 255

#define IP_TOS 1
#define IP_TTL 2
#define IP_MULTICAST_IF 32
#define IP_MULTICAST_TTL 33
#define IP_MULTICAST_LOOP 34

#define IPV6_CHECKSUM 7
#define IPV6_UNICAST_HOPS 16
#define IPV6_MULTICAST_IF 17
#define IPV6_MULTICAST_HOPS 18
#define IPV6_MULTICAST_LOOP 19
#define IPV6_V6ONLY 26
#define IPV6_RECVPKTINFO 49
#define IPV6_RECVHOPLIMIT 51
#define IPV6_RECVHOPOPTS 53
#define IPV6_RECVRTHDR 56
#define IPV6_RECVDSTOPTS 58
#define IPV6_RECVTCLASS 66
#define IPV6_TCLASS 67

#define MCAST_JOIN_GROUP 42
#define MCAST_LEAVE_GROUP 45

#define MSG_OOB 0x1
#define MSG_DONTROUTE 0x4
#define MSG_CTRUNC 0x8
#define MSG_TRUNC 0x20
#define MSG_EOR 0x80
#define MSG_WAITALL 0x100

#define AI_PASSIVE 0x1
#define AI_CANONNAME 0x2
#define AI_NUMERICHOST 0x4
#define AI_V4MAPPED 0x8
#define AI_ALL 0x10
#define AI_ADDRCONFIG 0x20
#define AI_NUMERICSERV 0x400

#define EAI_BADFLAGS (-1)
#define EAI_NONAME (-2)
#define EAI_AGAIN (-3)
#define EAI_FAIL (-4)
#define EAI_NODATA (-5)
#define EAI_FAMILY (-6)
#define EAI_SOCKTYPE (-7)
#define EAI_SERVICE (-8)
#define EAI_MEMORY (-10)
#define EAI_SYSTEM (-11)
#define EAI_OVERFLOW (-12)

#define NI_NUMERICHOST 0x1
#define NI_NUMERICSERV 0x2
#define NI_NOFQDN 0x4
#define NI_NAMEREQD 0x8
#define NI_DGRAM 0x10

#define IFF_UP 0x1
#define IFF_BROADCAST 0x2
#define IFF_DEBUG 0x4
#define IFF_LOOPBACK 0x8
#define IFF_POINTOPOINT 0x10
#define IFF_NOTRAILERS 0x20
#define IFF_RUNNING 0x40
#define IFF_NOARP 0x80
#define IFF_PROMISC 0x100
#define IFF_ALLMULTI 0x200
#define IFF_MASTER 0x400
#define IFF_SLAVE 0x800
#define IFF_MULTICAST 0x1000
#define IFF_PORTSEL 0x2000
#define IFF_AUTOMEDIA 0x4000
#define IFF_DYNAMIC 0x8000

#define SIOCGIFADDR 0x8915
#define SIOCGIFDSTADDR 0x8917
#define SIOCGIFBRDADDR 0x8919
#define SIOCGIFNETMASK 0x891b

#define MCL_CURRENT 1
#define MCL_FUTURE 2
#ifndef MS_ASYNC
#define MS_ASYNC 1
#define MS_INVALIDATE 2
#define MS_SYNC 4
#endif
#ifndef MADV_NORMAL
#define MADV_NORMAL 0
#endif
#ifndef MADV_RANDOM
#define MADV_RANDOM 1
#endif

#define POLLIN 0x1
#define POLLPRI 0x2
#define POLLOUT 0x4
#define POLLERR 0x8
#define POLLHUP 0x10
#define POLLNVAL 0x20
#define POLLRDNORM 0x40
#define POLLRDBAND 0x80
#define POLLWRNORM 0x100
#define POLLWRBAND 0x200

#ifndef S_IFLNK
#define S_IFLNK 0120000
#endif
#ifndef S_IFSOCK
#define S_IFSOCK 0140000
#endif
#ifndef S_ISUID
#define S_ISUID 04000
#define S_ISGID 02000
#define S_ISVTX 01000
#endif
#ifndef S_IRGRP
#define S_IRGRP 040
#define S_IWGRP 020
#define S_IXGRP 010
#define S_IRWXG 070
#define S_IROTH 04
#define S_IWOTH 02
#define S_IXOTH 01
#define S_IRWXO 07
#endif
#ifndef S_ISLNK
#define S_ISLNK(mode) (((mode) & S_IFMT) == S_IFLNK)
#endif
#ifndef S_ISSOCK
#define S_ISSOCK(mode) (((mode) & S_IFMT) == S_IFSOCK)
#endif

#ifndef WNOHANG
#define WNOHANG 1
#endif
#ifndef WUNTRACED
#define WUNTRACED 2
#endif
#ifndef WSTOPPED
#define WSTOPPED 2
#endif
#ifndef WEXITED
#define WEXITED 4
#endif
#ifndef WCONTINUED
#define WCONTINUED 8
#endif
#ifndef WNOWAIT
#define WNOWAIT 0x01000000
#endif

#ifndef CAP_CHOWN
#define CAP_CHOWN 0
#endif
#ifndef CAP_DAC_OVERRIDE
#define CAP_DAC_OVERRIDE 1
#endif
#ifndef CAP_DAC_READ_SEARCH
#define CAP_DAC_READ_SEARCH 2
#endif
#ifndef CAP_FOWNER
#define CAP_FOWNER 3
#endif
#ifndef CAP_FSETID
#define CAP_FSETID 4
#endif
#ifndef CAP_KILL
#define CAP_KILL 5
#endif
#ifndef CAP_SETGID
#define CAP_SETGID 6
#endif
#ifndef CAP_SETUID
#define CAP_SETUID 7
#endif
#ifndef CAP_SETPCAP
#define CAP_SETPCAP 8
#endif
#ifndef CAP_LINUX_IMMUTABLE
#define CAP_LINUX_IMMUTABLE 9
#endif
#ifndef CAP_NET_BIND_SERVICE
#define CAP_NET_BIND_SERVICE 10
#endif
#ifndef CAP_NET_BROADCAST
#define CAP_NET_BROADCAST 11
#endif
#ifndef CAP_NET_ADMIN
#define CAP_NET_ADMIN 12
#endif
#ifndef CAP_NET_RAW
#define CAP_NET_RAW 13
#endif
#ifndef CAP_IPC_LOCK
#define CAP_IPC_LOCK 14
#endif
#ifndef CAP_IPC_OWNER
#define CAP_IPC_OWNER 15
#endif
#ifndef CAP_SYS_MODULE
#define CAP_SYS_MODULE 16
#endif
#ifndef CAP_SYS_RAWIO
#define CAP_SYS_RAWIO 17
#endif
#ifndef CAP_SYS_CHROOT
#define CAP_SYS_CHROOT 18
#endif
#ifndef CAP_SYS_PTRACE
#define CAP_SYS_PTRACE 19
#endif
#ifndef CAP_SYS_PACCT
#define CAP_SYS_PACCT 20
#endif
#ifndef CAP_SYS_ADMIN
#define CAP_SYS_ADMIN 21
#endif
#ifndef CAP_SYS_BOOT
#define CAP_SYS_BOOT 22
#endif
#ifndef CAP_SYS_NICE
#define CAP_SYS_NICE 23
#endif
#ifndef CAP_SYS_RESOURCE
#define CAP_SYS_RESOURCE 24
#endif
#ifndef CAP_SYS_TIME
#define CAP_SYS_TIME 25
#endif
#ifndef CAP_SYS_TTY_CONFIG
#define CAP_SYS_TTY_CONFIG 26
#endif
#ifndef CAP_MKNOD
#define CAP_MKNOD 27
#endif
#ifndef CAP_LEASE
#define CAP_LEASE 28
#endif
#ifndef CAP_AUDIT_WRITE
#define CAP_AUDIT_WRITE 29
#endif
#ifndef CAP_AUDIT_CONTROL
#define CAP_AUDIT_CONTROL 30
#endif
#ifndef CAP_SETFCAP
#define CAP_SETFCAP 31
#endif
#ifndef CAP_MAC_OVERRIDE
#define CAP_MAC_OVERRIDE 32
#endif
#ifndef CAP_MAC_ADMIN
#define CAP_MAC_ADMIN 33
#endif
#ifndef CAP_SYSLOG
#define CAP_SYSLOG 34
#endif
#ifndef CAP_WAKE_ALARM
#define CAP_WAKE_ALARM 35
#endif
#ifndef CAP_LAST_CAP
#define CAP_LAST_CAP CAP_WAKE_ALARM
#endif

#define _SC_2_CHAR_TERM 201
#define _SC_2_C_BIND 202
#define _SC_2_C_DEV 203
#define _SC_2_C_VERSION 204
#define _SC_2_FORT_DEV 205
#define _SC_2_FORT_RUN 206
#define _SC_2_LOCALEDEF 207
#define _SC_2_SW_DEV 208
#define _SC_2_UPE 209
#define _SC_2_VERSION 210
#define _SC_AIO_LISTIO_MAX 211
#define _SC_AIO_MAX 212
#define _SC_AIO_PRIO_DELTA_MAX 213
#define _SC_ARG_MAX 214
#define _SC_ASYNCHRONOUS_IO 215
#define _SC_ATEXIT_MAX 216
#define _SC_AVPHYS_PAGES 217
#define _SC_BC_BASE_MAX 218
#define _SC_BC_DIM_MAX 219
#define _SC_BC_SCALE_MAX 220
#define _SC_BC_STRING_MAX 221
#define _SC_CHILD_MAX 222
#define _SC_CLK_TCK 223
#define _SC_COLL_WEIGHTS_MAX 224
#define _SC_DELAYTIMER_MAX 225
#define _SC_EXPR_NEST_MAX 226
#define _SC_FSYNC 227
#define _SC_GETGR_R_SIZE_MAX 228
#define _SC_GETPW_R_SIZE_MAX 229
#define _SC_IOV_MAX 230
#define _SC_JOB_CONTROL 231
#define _SC_LINE_MAX 232
#define _SC_LOGIN_NAME_MAX 233
#define _SC_MAPPED_FILES 234
#define _SC_MEMLOCK 235
#define _SC_MEMLOCK_RANGE 236
#define _SC_MEMORY_PROTECTION 237
#define _SC_MESSAGE_PASSING 238
#define _SC_MQ_OPEN_MAX 239
#define _SC_MQ_PRIO_MAX 240
#define _SC_NGROUPS_MAX 241
#define _SC_OPEN_MAX 242
#define _SC_PASS_MAX 243
#define _SC_PHYS_PAGES 244
#define _SC_PRIORITIZED_IO 245
#define _SC_PRIORITY_SCHEDULING 246
#define _SC_REALTIME_SIGNALS 247
#define _SC_RE_DUP_MAX 248
#define _SC_RTSIG_MAX 249
#define _SC_SAVED_IDS 250
#define _SC_SEMAPHORES 251
#define _SC_SEM_NSEMS_MAX 252
#define _SC_SEM_VALUE_MAX 253
#define _SC_SHARED_MEMORY_OBJECTS 254
#define _SC_SIGQUEUE_MAX 255
#define _SC_STREAM_MAX 256
#define _SC_SYNCHRONIZED_IO 257
#define _SC_THREADS 258
#define _SC_THREAD_ATTR_STACKADDR 259
#define _SC_THREAD_ATTR_STACKSIZE 260
#define _SC_THREAD_DESTRUCTOR_ITERATIONS 261
#define _SC_THREAD_KEYS_MAX 262
#define _SC_THREAD_PRIORITY_SCHEDULING 263
#define _SC_THREAD_PRIO_INHERIT 264
#define _SC_THREAD_PRIO_PROTECT 265
#define _SC_THREAD_SAFE_FUNCTIONS 266
#define _SC_THREAD_STACK_MIN 267
#define _SC_THREAD_THREADS_MAX 268
#define _SC_TIMERS 269
#define _SC_TIMER_MAX 270
#define _SC_TTY_NAME_MAX 271
#define _SC_TZNAME_MAX 272
#define _SC_VERSION 273
#define _SC_XBS5_ILP32_OFF32 274
#define _SC_XBS5_ILP32_OFFBIG 275
#define _SC_XBS5_LP64_OFF64 276
#define _SC_XBS5_LPBIG_OFFBIG 277
#define _SC_XOPEN_CRYPT 278
#define _SC_XOPEN_ENH_I18N 279
#define _SC_XOPEN_LEGACY 280
#define _SC_XOPEN_REALTIME 281
#define _SC_XOPEN_REALTIME_THREADS 282
#define _SC_XOPEN_SHM 283
#define _SC_XOPEN_UNIX 284
#define _SC_XOPEN_VERSION 285
#define _SC_XOPEN_XCU_VERSION 286

#define __NR_gettid 224

struct sockaddr_storage {
    sa_family_t ss_family;
    char ss_pad[126];
} __attribute__((aligned(4)));

struct in6_addr {
    uint8_t s6_addr[16];
};

struct sockaddr_in6 {
    sa_family_t sin6_family;
    in_port_t sin6_port;
    uint32_t sin6_flowinfo;
    struct in6_addr sin6_addr;
    uint32_t sin6_scope_id;
};

#define INET_ADDRSTRLEN 16
#define INET6_ADDRSTRLEN 46
#define IN6_IS_ADDR_V4MAPPED(a) \
    (memcmp((a)->s6_addr, "\0\0\0\0\0\0\0\0\0\0\377\377", 12) == 0)
#define IN6_IS_ADDR_UNSPECIFIED(a) \
    (memcmp((a)->s6_addr, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16) == 0)
#define IN6_IS_ADDR_LOOPBACK(a) \
    (memcmp((a)->s6_addr, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1", 16) == 0)

struct ip_mreqn {
    struct in_addr imr_multiaddr;
    struct in_addr imr_address;
    int imr_ifindex;
};

struct ipv6_mreq {
    struct in6_addr ipv6mr_multiaddr;
    int ipv6mr_interface;
};

struct group_req {
    uint32_t gr_interface;
    struct sockaddr_storage gr_group;
};

#ifndef COMPAT_LINGER
#define COMPAT_LINGER
struct linger {
    int l_onoff;
    int l_linger;
};
#endif

struct addrinfo {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    socklen_t ai_addrlen;
    struct sockaddr *ai_addr;
    char *ai_canonname;
    struct addrinfo *ai_next;
};

#define IF_NAMESIZE 16
#define IFNAMSIZ IF_NAMESIZE

struct ifreq {
    char ifr_name[IFNAMSIZ];
    union {
        struct sockaddr ifr_addr;
        struct sockaddr ifr_dstaddr;
        struct sockaddr ifr_broadaddr;
        struct sockaddr ifr_netmask;
        short ifr_flags;
        int ifr_ifindex;
    };
};

struct pollfd {
    int fd;
    short events;
    short revents;
};

struct passwd {
    char *pw_name;
    char *pw_passwd;
    unsigned int pw_uid;
    unsigned int pw_gid;
    char *pw_gecos;
    char *pw_dir;
    char *pw_shell;
};

struct statvfs {
    unsigned long f_bsize;
    unsigned long f_frsize;
    unsigned long long f_blocks;
    unsigned long long f_bfree;
    unsigned long long f_bavail;
    unsigned long long f_files;
    unsigned long long f_ffree;
    unsigned long long f_favail;
    unsigned long f_fsid;
    unsigned long f_flag;
    unsigned long f_namemax;
};

struct flock64 {
    short l_type;
    short l_whence;
    long long l_start;
    long long l_len;
    int l_pid;
};

typedef unsigned int tcflag_t;

struct termios {
    tcflag_t c_iflag;
    tcflag_t c_oflag;
    tcflag_t c_cflag;
    tcflag_t c_lflag;
    unsigned char c_cc[32];
};

#define ECHO 0x8
#define ECHOE 0x10
#define ECHOK 0x20
#define ECHONL 0x40
#define TCSAFLUSH 2

#ifdef __cplusplus
extern "C" {
#endif

int getsockname(int descriptor, struct sockaddr *address, socklen_t *length);
int getpeername(int descriptor, struct sockaddr *address, socklen_t *length);
int recvfrom(int descriptor, void *buffer, size_t length, int flags, struct sockaddr *address, socklen_t *address_length);
int sendto(int descriptor, const void *buffer, size_t length, int flags, const struct sockaddr *address, socklen_t address_length);

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **result);
void freeaddrinfo(struct addrinfo *list);
int getnameinfo(const struct sockaddr *address, socklen_t length, char *host, size_t host_length, char *service, size_t service_length, int flags);
const char *gai_strerror(int code);

int inet_pton(int family, const char *text, void *address);
const char *inet_ntop(int family, const void *address, char *text, socklen_t length);

char *if_indextoname(unsigned int index, char *name);
int ioctl(int descriptor, int request, ...);
int poll(struct pollfd *descriptors, unsigned int count, int timeout);

int getpwnam_r(const char *name, struct passwd *entry, char *buffer, size_t size, struct passwd **result);
int getpwuid_r(unsigned int uid, struct passwd *entry, char *buffer, size_t size, struct passwd **result);

int statvfs(const char *path, struct statvfs *information);
int fstatvfs(int descriptor, struct statvfs *information);

long sendfile(int out, int in, long *offset, size_t count);
int mincore(void *address, size_t length, unsigned char *vector);
int mlock(const void *address, size_t length);
int munlock(const void *address, size_t length);
int msync(void *address, size_t length, int flags);

int pread64(int descriptor, void *buffer, size_t count, long long offset);
int pwrite64(int descriptor, const void *buffer, size_t count, long long offset);

int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
char *strsignal(int number);
long syscall(long number, ...);
int lchown(const char *path, unsigned int owner, unsigned int group);

int tcgetattr(int descriptor, struct termios *state);
int tcsetattr(int descriptor, int actions, const struct termios *state);
int tcdrain(int descriptor);
int tcsendbreak(int descriptor, int duration);

#ifdef __cplusplus
}

static inline int dirfd(DIR *directory)
{
    (void) directory;
    return -1;
}

static inline int mkdir(const char *path, int mode)
{
    (void) mode;
    return mkdir(path);
}
#endif

#endif
