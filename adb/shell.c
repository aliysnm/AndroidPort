#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "paths.h"

static char cwd[PATH_LEN] = "/";
static int last_status = 0;

static int resolve_host(const char *arg, char *norm, char *host, size_t hsize)
{
    if (!normalize_path(cwd, arg, norm))
        return 0;
    host_path(norm, host, hsize);
    return 1;
}

static int run_external(const char *prog, char *const argv[], const char *classpath)
{
    pid_t pid = fork();
    int status = 0;
    if (pid < 0)
        return 1;
    if (pid == 0) {
        if (classpath && *classpath)
            setenv("CLASSPATH", classpath, 1);
        execv(prog, argv);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

static void print_props(const char *key)
{
    static const char *const files[] = {
        "/default.prop", "/system/build.prop", "/data/local.prop", "/data/hardware.prop", "/data/persist.prop"
    };
    char found[256] = "";
    int has = 0;
    unsigned int i;
    for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char host[PATH_LEN], line[256];
        FILE *f;
        host_path(files[i], host, sizeof(host));
        f = fopen(host, "rb");
        while (f && fgets(line, sizeof(line), f)) {
            char *eq;
            if (line[0] == '#' || line[0] == '\r' || line[0] == '\n')
                continue;
            eq = strchr(line, '=');
            if (!eq)
                continue;
            *eq++ = 0;
            eq[strcspn(eq, "\r\n")] = 0;
            if (!key)
                printf("[%s]: [%s]\n", line, eq);
            else if (!strcmp(line, key)) {
                snprintf(found, sizeof(found), "%s", eq);
                has = 1;
            }
        }
        if (f)
            fclose(f);
    }
    if (key && has)
        printf("%s\n", found);
}

static int cmd_ls(int argc, char **argv)
{
    const char *target = argc > 1 ? argv[1] : ".";
    char norm[PATH_LEN], host[PATH_LEN];
    DIR *d;
    struct dirent *ent;
    if (!resolve_host(target, norm, host, sizeof(host))) {
        fprintf(stderr, "ls: invalid path\n");
        return 1;
    }
    d = opendir(host);
    if (!d) {
        perror("ls");
        return 1;
    }
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.')
            continue;
        printf("%s\n", ent->d_name);
    }
    closedir(d);
    return 0;
}

static int cmd_cat(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++) {
        char norm[PATH_LEN], host[PATH_LEN];
        FILE *f;
        unsigned char buf[4096];
        size_t n;
        if (!resolve_host(argv[i], norm, host, sizeof(host)))
            return 1;
        f = fopen(host, "rb");
        if (!f) {
            perror("cat");
            return 1;
        }
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
            fwrite(buf, 1, n, stdout);
        fclose(f);
    }
    return 0;
}

static int cmd_logcat(void)
{
    const char *logs = getenv("ANDROID_LOGS");
    char dir[PATH_LEN];
    DIR *d;
    struct dirent *ent;
    if (logs && *logs)
        snprintf(dir, sizeof(dir), "%s", logs);
    else
        snprintf(dir, sizeof(dir), "%s/../logs", image_root);
    d = opendir(dir);
    if (!d)
        return 1;
    while ((ent = readdir(d)) != NULL) {
        size_t len = strlen(ent->d_name);
        if (len > 8 && !strcmp(ent->d_name + len - 8, ".err.txt")) {
            char p[PATH_LEN], line[1024];
            FILE *f;
            snprintf(p, sizeof(p), "%s/%s", dir, ent->d_name);
            f = fopen(p, "rb");
            while (f && fgets(line, sizeof(line), f))
                fputs(line, stdout);
            if (f) fclose(f);
        }
    }
    closedir(d);
    return 0;
}

static int try_system_script(int argc, char **argv)
{
    char script_path[PATH_LEN], line[512], cp[512] = "", cls[256] = "";
    FILE *f;
    snprintf(script_path, sizeof(script_path), "%s/system/bin/%s", image_root, argv[0]);
    f = fopen(script_path, "rb");
    if (!f)
        return -1;
    while (fgets(line, sizeof(line), f)) {
        char *p;
        if ((p = strstr(line, "CLASSPATH=")) != NULL) {
            p += 10;
            p[strcspn(p, " \t\r\n")] = 0;
            snprintf(cp, sizeof(cp), "%s", p);
        }
        if ((p = strstr(line, "app_process")) != NULL) {
            char *tok = strstr(p, "/bin ");
            if (tok) {
                tok += 5;
                while (*tok == ' ') tok++;
                tok[strcspn(tok, " \t\r\n\"")] = 0;
                snprintf(cls, sizeof(cls), "%s", tok);
            }
        }
    }
    fclose(f);
    if (!cls[0])
        return -1;
    {
        char prog[PATH_LEN];
        char *nargv[64];
        int n = 0, i;
        snprintf(prog, sizeof(prog), "%s/app_process", run_dir);
        nargv[n++] = (char *) "app_process";
        nargv[n++] = (char *) "-Xrs";
        nargv[n++] = (char *) "-Xint:fast";
        nargv[n++] = (char *) "/system/bin";
        nargv[n++] = cls;
        for (i = 1; i < argc && n < 63; i++)
            nargv[n++] = argv[i];
        nargv[n] = NULL;
        return run_external(prog, nargv, cp);
    }
}

static int exec_single(char *line)
{
    char *argv[64];
    int argc = 0;
    char *p = line;
    while (*p && argc < 63) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            p++;
        if (!*p)
            break;
        if (*p == '"' || *p == '\'') {
            char q = *p++;
            argv[argc++] = p;
            while (*p && *p != q)
                p++;
            if (*p) *p++ = 0;
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
                p++;
            if (*p) *p++ = 0;
        }
    }
    argv[argc] = NULL;
    if (argc == 0)
        return 0;
    if (!strcmp(argv[0], "exit"))
        exit(argc > 1 ? atoi(argv[1]) : last_status);
    if (!strcmp(argv[0], "pwd")) {
        printf("%s\n", cwd);
        return 0;
    }
    if (!strcmp(argv[0], "cd")) {
        char norm[PATH_LEN], host[PATH_LEN];
        struct stat st;
        const char *target = argc > 1 ? argv[1] : "/";
        if (!resolve_host(target, norm, host, sizeof(host)) || stat(host, &st) != 0 || !S_ISDIR(st.st_mode)) {
            fprintf(stderr, "cd: %s: no such directory\n", target);
            return 1;
        }
        snprintf(cwd, sizeof(cwd), "%s", norm);
        return 0;
    }
    if (!strcmp(argv[0], "echo")) {
        int i;
        for (i = 1; i < argc; i++)
            printf("%s%s", i > 1 ? " " : "", argv[i]);
        printf("\n");
        return 0;
    }
    if (!strcmp(argv[0], "id")) {
        printf("uid=0(root) gid=0(root)\n");
        return 0;
    }
    if (!strcmp(argv[0], "whoami")) {
        printf("root\n");
        return 0;
    }
    if (!strcmp(argv[0], "uname")) {
        struct utsname u;
        uname(&u);
        printf("%s\n", u.sysname);
        return 0;
    }
    if (!strcmp(argv[0], "true")) return 0;
    if (!strcmp(argv[0], "false")) return 1;
    if (!strcmp(argv[0], "ls")) return cmd_ls(argc, argv);
    if (!strcmp(argv[0], "cat")) return cmd_cat(argc, argv);
    if (!strcmp(argv[0], "getprop")) {
        print_props(argc > 1 ? argv[1] : NULL);
        return 0;
    }
    if (!strcmp(argv[0], "setprop") && argc >= 3) {
        if (!strncmp(argv[1], "persist.", 8)) {
            char host[PATH_LEN];
            FILE *f;
            host_path("/data/persist.prop", host, sizeof(host));
            f = fopen(host, "ab");
            if (f) {
                fprintf(f, "%s=%s\n", argv[1], argv[2]);
                fclose(f);
            }
        }
        return 0;
    }
    if (!strcmp(argv[0], "mkdir") && argc > 1) {
        char norm[PATH_LEN], host[PATH_LEN];
        if (!resolve_host(argv[argc - 1], norm, host, sizeof(host)) || !writable_path(norm))
            return 1;
        return mkdir(host, 0755) == 0 ? 0 : 1;
    }
    if (!strcmp(argv[0], "rm") && argc > 1) {
        char norm[PATH_LEN], host[PATH_LEN];
        if (!resolve_host(argv[argc - 1], norm, host, sizeof(host)) || !writable_path(norm))
            return 1;
        return unlink(host) == 0 ? 0 : 1;
    }
    if (!strcmp(argv[0], "rmdir") && argc > 1) {
        char norm[PATH_LEN], host[PATH_LEN];
        if (!resolve_host(argv[argc - 1], norm, host, sizeof(host)) || !writable_path(norm))
            return 1;
        return rmdir(host) == 0 ? 0 : 1;
    }
    if (!strcmp(argv[0], "reboot")) {
        if (argc > 1 && !strcmp(argv[1], "-p"))
            power_request("shutdown");
        else if (argc > 1 && !strcmp(argv[1], "recovery"))
            power_request("recovery");
        else
            power_request("reboot");
        return 0;
    }
    if (!strcmp(argv[0], "logcat"))
        return cmd_logcat();
    if (!strcmp(argv[0], "sleep") && argc > 1) {
        sleep((unsigned int) atoi(argv[1]));
        return 0;
    }
    if (!strcmp(argv[0], "dumpsys") || !strcmp(argv[0], "service")) {
        char prog[PATH_LEN];
        snprintf(prog, sizeof(prog), "%s/%s", run_dir, argv[0]);
        return run_external(prog, argv, NULL);
    }
    {
        int r = try_system_script(argc, argv);
        if (r >= 0)
            return r;
    }
    fprintf(stderr, "%s: not found\n", argv[0]);
    return 127;
}

static int run_line(const char *cmd)
{
    char copy[4096];
    char *part, *save = NULL;
    snprintf(copy, sizeof(copy), "%s", cmd);
    part = strtok_r(copy, ";", &save);
    while (part) {
        last_status = exec_single(part);
        fflush(stdout);
        fflush(stderr);
        part = strtok_r(NULL, ";", &save);
    }
    return last_status;
}

int main(int argc, char **argv)
{
    char line[4096];
    init_paths();
    if (argc >= 3 && !strcmp(argv[1], "-c"))
        return run_line(argv[2]);
    while (1) {
        printf("root@android:%s # ", cwd);
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin))
            break;
        run_line(line);
    }
    return last_status;
}
