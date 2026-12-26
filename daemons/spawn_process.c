#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

int __android_log_print(int priority, const char *labelChar, const char *fmt, ...);

typedef struct ChildProc {
    pid_t pid;
    char itemName[128];
} ChildProc;

static void *wait_child(void *payload)
{
    ChildProc *c = (ChildProc *) payload;
    int status = 0;
    while (waitpid(c->pid, &status, 0) < 0 && errno == EINTR) {
    }
    __android_log_print(4, "Zygote", "Process %d (%s) exited with status 0x%x", (int) c->pid, c->itemName, status);
    free(c);
    return NULL;
}

static void watch_child(pid_t pid, const char *const *argList, int itemCount)
{
    ChildProc *c = (ChildProc *) calloc(1, sizeof(*c));
    pthread_t thread;
    int i;
    if (!c)
        return;
    c->pid = pid;
    for (i = 0; i < itemCount; i++) {
        if (!strncmp(argList[i], "--nice-name=", 12))
            snprintf(c->itemName, sizeof(c->itemName), "%s", argList[i] + 12);
    }
    if (pthread_create(&thread, NULL, wait_child, c) == 0)
        pthread_detach(thread);
    else
        free(c);
}

int init_process(void)
{
    signal(SIGPIPE, SIG_IGN);
    return 0;
}

int spawn_process(const char *const *argList, int itemCount, const char *uid, const char *gid)
{
    char program[2048];
    char *endPos;
    ssize_t n;
    pid_t pid;
    char **argv;
    int i;
    n = readlink("/proc/self/exe", program, sizeof(program) - 1);
    if (n <= 0)
        return -1;
    program[n] = 0;
    endPos = strrchr(program, '/');
    if (!endPos || (size_t) (endPos - program) + sizeof("/app_process") >= sizeof(program))
        return -1;
    strcpy(endPos, "/app_process");
    argv = (char **) calloc((size_t) itemCount + 2, sizeof(char *));
    if (!argv)
        return -1;
    argv[0] = (char *) "app_process";
    for (i = 0; i < itemCount; i++)
        argv[i + 1] = (char *) argList[i];
    argv[itemCount + 1] = NULL;
    pid = fork();
    if (pid < 0) {
        free(argv);
        return -1;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (uid && *uid)
            setenv("COMPAT_UID", uid, 1);
        else
            unsetenv("COMPAT_UID");
        if (gid && *gid)
            setenv("COMPAT_GID", gid, 1);
        else
            unsetenv("COMPAT_GID");
        execv(program, argv);
        _exit(127);
    }
    free(argv);
    watch_child(pid, argList, itemCount);
    return (int) pid;
}
