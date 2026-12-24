#ifndef COMPAT_SIGNAL_H
#define COMPAT_SIGNAL_H

#include_next <signal.h>

#ifndef COMPAT_SIGNAL_EXTRAS
#define COMPAT_SIGNAL_EXTRAS

#include <sys/types.h>

#define SIGHUP 1
#define SIGQUIT 3
#define SIGBUS 7
#define SIGKILL 9
#define SIGUSR1 10
#define SIGUSR2 12
#define SIGPIPE 13
#define SIGSTKFLT 16
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19

#define SIG_BLOCK 0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

#define SA_SIGINFO 0x00000004
#define SA_RESTART 0x10000000
#define SA_NOCLDSTOP 0x00000001

typedef _sigset_t sigset_t;

typedef struct siginfo {
    int si_signo;
    int si_code;
    int si_errno;
    pid_t si_pid;
    unsigned int si_uid;
    int si_status;
    void *si_addr;
} siginfo_t;

struct sigaction {
    void (*sa_handler)(int);
    void (*sa_sigaction)(int, siginfo_t *, void *);
    sigset_t sa_mask;
    int sa_flags;
};

static inline int sigemptyset(sigset_t *set)
{
    *set = 0;
    return 0;
}

static inline int sigfillset(sigset_t *set)
{
    *set = (sigset_t) -1;
    return 0;
}

static inline int sigaddset(sigset_t *set, int number)
{
    *set |= (sigset_t) 1 << (number - 1);
    return 0;
}

static inline int sigdelset(sigset_t *set, int number)
{
    *set &= ~((sigset_t) 1 << (number - 1));
    return 0;
}

static inline int sigismember(const sigset_t *set, int number)
{
    return (int) ((*set >> (number - 1)) & 1);
}

#ifdef __cplusplus
extern "C" {
#endif

int sigaction(int number, const struct sigaction *action, struct sigaction *previous);
int sigprocmask(int how, const sigset_t *set, sigset_t *previous);
int sigwait(const sigset_t *set, int *number);
int sigsuspend(const sigset_t *set);
int kill(pid_t pid, int number);

#ifdef __cplusplus
}
#endif

#endif
#endif
