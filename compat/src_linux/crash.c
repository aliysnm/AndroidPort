#define _GNU_SOURCE
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void crash_handler(int sig)
{
    void *frames[32];
    int n = backtrace(frames, 32);
    char msg[64];
    int len = snprintf(msg, sizeof(msg), "Fatal signal %d\n", sig);
    if (len > 0)
        (void) write(STDERR_FILENO, msg, (size_t) len);
    backtrace_symbols_fd(frames, n, STDERR_FILENO);
    signal(sig, SIG_DFL);
    raise(sig);
}

__attribute__((constructor))
static void install_crash_handler(void)
{
    signal(SIGPIPE, SIG_IGN);
    signal(SIGSEGV, crash_handler);
    signal(SIGBUS, crash_handler);
    signal(SIGILL, crash_handler);
    signal(SIGFPE, crash_handler);
    signal(SIGABRT, crash_handler);
}
