#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int compat_run_dexopt(const char *const *argv)
{
    char exe[2048];
    char program[2048];
    char *slash;
    ssize_t n;
    pid_t pid;
    int status = 0;
    n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0)
        return -1;
    exe[n] = 0;
    slash = strrchr(exe, '/');
    if (!slash)
        return -1;
    *slash = 0;
    snprintf(program, sizeof(program), "%s/dexopt", exe);
    pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        execv(program, (char *const *) argv);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
