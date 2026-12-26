#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <SDL2/SDL.h>
#include "setup.h"

#define INSTALL_RETRY_LIMIT 90
#define INSTALL_WAIT_SEC 180

static pthread_mutex_t install_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned int install_seq = 0;

typedef struct {
    void *window;
    char path[2048];
} InstallTask;

static int copy_file(const char *src, const char *dst)
{
    int in_fd = open(src, O_RDONLY | O_CLOEXEC);
    int out_fd;
    unsigned char buf[65536];
    ssize_t n;
    if (in_fd < 0)
        return 0;
    out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return 0;
    }
    while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out_fd, buf + off, (size_t) (n - off));
            if (w <= 0) {
                close(in_fd);
                close(out_fd);
                unlink(dst);
                return 0;
            }
            off += w;
        }
    }
    close(in_fd);
    close(out_fd);
    return n == 0;
}

static int run_pm_install(const char *apk_virtual, char *out, size_t out_size)
{
    char exe[2048];
    char program[2048];
    char *slash;
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    int pfd[2];
    pid_t pid;
    size_t used = 0;
    int status = 0;
    out[0] = 0;
    if (n <= 0)
        return -1;
    exe[n] = 0;
    slash = strrchr(exe, '/');
    if (!slash)
        return -1;
    *slash = 0;
    snprintf(program, sizeof(program), "%s/app_process", exe);
    if (pipe2(pfd, O_CLOEXEC) != 0)
        return -1;
    pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        char *argv[] = {
            (char *) "app_process",
            (char *) "-Xrs",
            (char *) "-Xint:fast",
            (char *) "/system/bin",
            (char *) "com.android.commands.pm.Pm",
            (char *) "install",
            (char *) "-r",
            (char *) apk_virtual,
            NULL
        };
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        setenv("CLASSPATH", "/system/framework/pm.jar", 1);
        execv(program, argv);
        _exit(127);
    }
    close(pfd[1]);
    while (used + 1 < out_size) {
        ssize_t r = read(pfd[0], out + used, out_size - 1 - used);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        used += (size_t) r;
    }
    out[used] = 0;
    close(pfd[0]);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void show_install_error(void *window, const char *output)
{
    const char *msg = "The app could not be installed.";
    if (strstr(output, "INSTALL_FAILED_OLDER_SDK"))
        msg = "This APK requires a newer version of Android than 4.4.";
    else if (strstr(output, "INSTALL_PARSE_FAILED"))
        msg = "The APK file could not be parsed.";
    else if (strstr(output, "INSTALL_FAILED_INSUFFICIENT_STORAGE"))
        msg = "Not enough storage space to install this app.";
    else if (strstr(output, "INSTALL_FAILED_UPDATE_INCOMPATIBLE"))
        msg = "An incompatible version of this app is already installed.";
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Android", msg, (SDL_Window *) window);
}

static void *install_thread(void *arg)
{
    InstallTask *task = (InstallTask *) arg;
    const char *root = getenv("COMPAT_ROOT");
    char dest_host[2048];
    char dest_virt[256];
    char output[4096];
    unsigned int id;
    int attempt;
    int ok = 0;
    if (!root || !*root) {
        free(task);
        return NULL;
    }
    pthread_mutex_lock(&install_lock);
    id = __atomic_add_fetch(&install_seq, 1, __ATOMIC_RELAXED);
    snprintf(dest_virt, sizeof(dest_virt), "/data/local/tmp/install_%u.apk", id);
    snprintf(dest_host, sizeof(dest_host), "%s%s", root, dest_virt);
    if (copy_file(task->path, dest_host)) {
        for (attempt = 0; attempt < INSTALL_RETRY_LIMIT; attempt++) {
            run_pm_install(dest_virt, output, sizeof(output));
            if (strstr(output, "Success")) {
                ok = 1;
                break;
            }
            if (strstr(output, "Failure") || strstr(output, "INSTALL_"))
                break;
            sleep(2);
        }
        unlink(dest_host);
        if (!ok)
            show_install_error(task->window, output);
    } else {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Android", "Could not read the APK file.", (SDL_Window *) task->window);
    }
    pthread_mutex_unlock(&install_lock);
    free(task);
    return NULL;
}

void start_install(void *window, const char *file_path)
{
    size_t len;
    InstallTask *task;
    pthread_t th;
    if (!file_path)
        return;
    len = strlen(file_path);
    if (len < 4 || strcasecmp(file_path + len - 4, ".apk") != 0)
        return;
    task = (InstallTask *) calloc(1, sizeof(*task));
    if (!task)
        return;
    task->window = window;
    snprintf(task->path, sizeof(task->path), "%s", file_path);
    if (pthread_create(&th, NULL, install_thread, task) == 0)
        pthread_detach(th);
    else
        free(task);
}
