#ifndef COMPAT_SYS_SOCKET_H
#define COMPAT_SYS_SOCKET_H

#include <stddef.h>
#include <sys/types.h>
#include <sys/uio.h>

typedef int socklen_t;
typedef unsigned short sa_family_t;

#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_LOCAL AF_UNIX
#define AF_INET 2
#define PF_UNSPEC AF_UNSPEC
#define PF_UNIX AF_UNIX
#define PF_LOCAL AF_UNIX
#define PF_INET AF_INET

#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_SEQPACKET 5

#define SOL_SOCKET 1
#define SO_REUSEADDR 2
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_PASSCRED 16
#define SO_SNDTIMEO 21
#define SO_RCVTIMEO 20
#define SO_MARK 36
#define SO_ERROR 4
#define SO_KEEPALIVE 9
#define SO_PEERCRED 17

#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2

#define MSG_OOB 0x1
#define MSG_PEEK 0x2
#define MSG_CTRUNC 0x8
#define MSG_ERRQUEUE 0x2000
#define MSG_DONTWAIT 0x40
#define MSG_NOSIGNAL 0x4000

#define SO_LINGER 13
#ifndef FIONREAD
#define FIONREAD 0x541B
#endif
#define TIOCOUTQ 0x5411

#ifndef COMPAT_LINGER
#define COMPAT_LINGER
struct linger {
    int l_onoff;
    int l_linger;
};
#endif

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};

struct msghdr {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    size_t msg_iovlen;
    void *msg_control;
    size_t msg_controllen;
    int msg_flags;
};

struct cmsghdr {
    size_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
};

struct ucred {
    int pid;
    unsigned int uid;
    unsigned int gid;
};

#define SCM_RIGHTS 0x01
#define CMSG_ALIGN(length) (((length) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_SPACE(length) (CMSG_ALIGN(sizeof(struct cmsghdr)) + CMSG_ALIGN(length))
#define CMSG_LEN(length) (CMSG_ALIGN(sizeof(struct cmsghdr)) + (length))
#define CMSG_DATA(header) ((unsigned char *) (header) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_FIRSTHDR(message) \
    ((message)->msg_controllen >= sizeof(struct cmsghdr) ? (struct cmsghdr *) (message)->msg_control : (struct cmsghdr *) 0)
#define CMSG_NXTHDR(message, header) ((struct cmsghdr *) 0)

#ifdef __cplusplus
extern "C" {
#endif

int socket(int domain, int type, int protocol);
int socketpair(int domain, int type, int protocol, int descriptors[2]);
int bind(int descriptor, const struct sockaddr *address, socklen_t length);
int listen(int descriptor, int backlog);
int accept(int descriptor, struct sockaddr *address, socklen_t *length);
int connect(int descriptor, const struct sockaddr *address, socklen_t length);
int shutdown(int descriptor, int how);
int setsockopt(int descriptor, int level, int option, const void *value, socklen_t length);
int getsockopt(int descriptor, int level, int option, void *value, socklen_t *length);
int send(int descriptor, const void *buffer, size_t length, int flags);
int recv(int descriptor, void *buffer, size_t length, int flags);
int sendmsg(int descriptor, const struct msghdr *message, int flags);
int recvmsg(int descriptor, struct msghdr *message, int flags);

#ifdef __cplusplus
}
#endif

#endif
