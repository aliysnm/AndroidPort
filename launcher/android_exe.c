#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PATH_LEN 1024
#define SCREEN_DENSITY 160
#define RESTART_LIMIT 2
#define RESULT_CRASHED 2
#define RESULT_SHUTDOWN 3
#define RESULT_REBOOT 4
#define RESULT_RECOVERY 5

static char home_root[PATH_LEN];
static char app_root[PATH_LEN];
static char run_dir[PATH_LEN];
static char bin64_dir[PATH_LEN];
static char logs_dir[PATH_LEN];
static char runtime_dir[PATH_LEN];
static pid_t children[16];
static int child_count = 0;

static int file_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static void show_error(const char *msg)
{
    fprintf(stderr, "AndroidPort: %s\n", msg);
    if (fork() == 0) {
        execlp("zenity", "zenity", "--error", "--title=AndroidPort", "--text", msg, NULL);
        execlp("kdialog", "kdialog", "--error", msg, "--title", "AndroidPort", NULL);
        _exit(127);
    }
}

static void mkdir_p(const char *path)
{
    char buf[PATH_LEN];
    char *p;
    snprintf(buf, sizeof(buf), "%s", path);
    for (p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(buf, 0755);
            *p = '/';
        }
    }
    mkdir(buf, 0755);
}

static void ensure_home_dir(const char *rel)
{
    char full[PATH_LEN];
    snprintf(full, sizeof(full), "%s/%s", home_root, rel);
    mkdir_p(full);
}

static int copy_file(const char *src, const char *dst)
{
    int in_fd = open(src, O_RDONLY | O_CLOEXEC);
    int out_fd;
    unsigned char buf[65536];
    ssize_t n;
    if (in_fd < 0)
        return 0;
    out_fd = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return errno == EEXIST;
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

static int copy_tree(const char *src, const char *dst)
{
    DIR *d = opendir(src);
    struct dirent *ent;
    int ok = 1;
    mkdir_p(dst);
    if (!d)
        return 0;
    while ((ent = readdir(d)) != NULL) {
        char k[PATH_LEN], h[PATH_LEN];
        struct stat st;
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        snprintf(k, sizeof(k), "%s/%s", src, ent->d_name);
        snprintf(h, sizeof(h), "%s/%s", dst, ent->d_name);
        if (stat(k, &st) == 0 && S_ISDIR(st.st_mode))
            ok = copy_tree(k, h) && ok;
        else if (!file_exists(h))
            ok = copy_file(k, h) && ok;
    }
    closedir(d);
    return ok;
}

static int remove_contents(const char *folder, int keep_host_settings)
{
    DIR *d = opendir(folder);
    struct dirent *ent;
    int ok = 1;
    if (!d)
        return errno == ENOENT;
    while ((ent = readdir(d)) != NULL) {
        char child[PATH_LEN];
        struct stat st;
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        if (keep_host_settings && (!strcmp(ent->d_name, "screen.txt") || !strcmp(ent->d_name, "modem.conf")))
            continue;
        snprintf(child, sizeof(child), "%s/%s", folder, ent->d_name);
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
            ok = remove_contents(child, 0) && ok;
            if (rmdir(child) != 0)
                ok = 0;
        } else {
            if (unlink(child) != 0)
                ok = 0;
        }
    }
    closedir(d);
    return ok;
}

static void set_env_number(const char *name, int number)
{
    char value[16];
    snprintf(value, sizeof(value), "%d", number);
    setenv(name, value, 1);
}

static void apply_screen(void)
{
    int w = 1280, h = 800;
    char path[PATH_LEN];
    FILE *f;
    snprintf(path, sizeof(path), "%s/image/data/screen.txt", home_root);
    f = fopen(path, "rb");
    if (f) {
        int tw = 0, th = 0;
        if (fscanf(f, "%d %d", &tw, &th) == 2 && tw >= 320 && tw <= 8192 && th >= 320 && th <= 8192) {
            w = tw;
            h = th;
        }
        fclose(f);
    }
    set_env_number("WINDOW_WIDTH", w);
    set_env_number("WINDOW_HEIGHT", h);
    set_env_number("SCREEN_WIDTH", w);
    set_env_number("SCREEN_HEIGHT", h);
    set_env_number("SCREEN_DPI", SCREEN_DENSITY);
}

static int read_dmi(const char *name, char *out, size_t size)
{
    char path[256];
    FILE *f;
    snprintf(path, sizeof(path), "/sys/class/dmi/id/%s", name);
    f = fopen(path, "rb");
    if (!f)
        return 0;
    if (!fgets(out, (int) size, f)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
    return out[0] != 0;
}

static int stock_property(const char *key, char *value, size_t size)
{
    char path[PATH_LEN], line[256];
    size_t len = strlen(key);
    int found = 0;
    FILE *f;
    snprintf(path, sizeof(path), "%s/image/system/build.prop", home_root);
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (!found && fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, len) || line[len] != '=')
            continue;
        line[strcspn(line, "\r\n")] = 0;
        snprintf(value, size, "%s", line + len + 1);
        found = 1;
    }
    fclose(f);
    return found;
}

static void write_stamped(FILE *f, const char *key, const char *stock, const char *number)
{
    char value[256];
    const char *at;
    if (!stock_property(key, value, sizeof(value)))
        return;
    at = strstr(value, stock);
    if (at)
        fprintf(f, "%s=%.*s%s%s\n", key, (int) (at - value), value, number, at + strlen(stock));
}

static void write_hardware(void)
{
    char path[PATH_LEN];
    char manufacturer[64] = "", product[64] = "LinuxPC", family[64] = "", model[92], number[92];
    char owner[64] = "";
    FILE *f;
    snprintf(path, sizeof(path), "%s/build_owner.txt", app_root);
    f = fopen(path, "rb");
    if (f) {
        if (fgets(owner, sizeof(owner), f))
            owner[strcspn(owner, "\r\n")] = 0;
        fclose(f);
    }
    read_dmi("product_name", product, sizeof(product));
    read_dmi("sys_vendor", manufacturer, sizeof(manufacturer));
    read_dmi("product_family", family, sizeof(family));
    if (!strcmp(family, product))
        family[0] = 0;
    snprintf(model, sizeof(model), "%.60s%s%.28s", family, family[0] ? " " : "", product);
    snprintf(number, sizeof(number), "%s%s%s", owner, owner[0] ? "@" : "", product);
    snprintf(path, sizeof(path), "%s/image/data/hardware.prop", home_root);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "ro.sf.lcd_density=%d\nro.build.characteristics=tablet\n", SCREEN_DENSITY);
    fprintf(f, "ro.product.model=%s\n", model);
    fprintf(f, "ro.build.display.id=%s\ngsm.version.baseband=%s\n", number, number);
    if (manufacturer[0])
        fprintf(f, "ro.product.manufacturer=%s\n", manufacturer);
    setenv("ANDROIDPORT_BUILD", number, 1);
    {
        char stock[32];
        if (stock_property("ro.build.version.incremental", stock, sizeof(stock)) && stock[0]) {
            fprintf(f, "ro.androidport.stock=%s\nro.build.version.incremental=%s\n", stock, number);
            write_stamped(f, "ro.build.description", stock, number);
            write_stamped(f, "ro.build.fingerprint", stock, number);
        }
    }
    fclose(f);
}

static void write_proc_version(void)
{
    char path[PATH_LEN], date_buf[64];
    struct utsname u;
    time_t now = time(NULL);
    const char *build = getenv("ANDROIDPORT_BUILD");
    FILE *f;
    memset(&u, 0, sizeof(u));
    uname(&u);
    strftime(date_buf, sizeof(date_buf), "%a %b %d %H:%M:%S %Y", localtime(&now));
    snprintf(path, sizeof(path), "%s/image/proc/version", home_root);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "Linux version %s (%s) (gcc version %s ) #1 %s\n",
            u.release[0] ? u.release : "6.0", build ? build : "AndroidPort", __VERSION__, date_buf);
    fclose(f);
}

static void setup_environment(void)
{
    static const char *const classes[] = {
        "core", "conscrypt", "okhttp", "core-junit", "bouncycastle", "ext", "framework", "framework2",
        "telephony-common", "voip-common", "mms-common", "android.policy", "services", "apache-xml", "webviewchromium"
    };
    char boot_cp[4096];
    char image_path[PATH_LEN];
    size_t n = 0;
    unsigned int i;
    setenv("ANDROID_ROOT", "/system", 1);
    setenv("ANDROID_DATA", "/data", 1);
    setenv("CLASSPATH", "", 1);
    setenv("EXTERNAL_STORAGE", "/storage/sdcard", 1);
    setenv("ANDROID_STORAGE", "/storage", 1);
    setenv("ANDROID_ASSETS", "/system/app", 1);
    setenv("ASEC_MOUNTPOINT", "/mnt/asec", 1);
    setenv("LOOP_MOUNTPOINT", "/mnt/obb", 1);
    if (!getenv("ANDROID_LOG_TAGS"))
        setenv("ANDROID_LOG_TAGS", "*:i", 1);
    if (!getenv("SURFACE_HIDDEN"))
        setenv("SURFACE_HIDDEN", "0", 1);
    for (i = 0; i < sizeof(classes) / sizeof(classes[0]); i++)
        n += (size_t) snprintf(boot_cp + n, sizeof(boot_cp) - n, "%s/system/framework/%s.jar", i ? ":" : "", classes[i]);
    setenv("BOOTCLASSPATH", boot_cp, 1);
    snprintf(image_path, sizeof(image_path), "%s/image", home_root);
    setenv("COMPAT_ROOT", image_path, 1);
    setenv("ANDROIDPORT_RUNTIME", runtime_dir, 1);
    setenv("ANDROID_RUN", run_dir, 1);
    setenv("ANDROID_BIN64", bin64_dir, 1);
    setenv("ANDROID_LOGS", logs_dir, 1);
    if (getenv("DISPLAY") && !getenv("SDL_VIDEODRIVER"))
        setenv("SDL_VIDEODRIVER", "x11", 1);
    {
        const char *old_ld = getenv("LD_LIBRARY_PATH");
        char new_ld[4096];
        if (old_ld && *old_ld) {
            if (!strstr(old_ld, run_dir))
                snprintf(new_ld, sizeof(new_ld), "%s:%s:/vendor/lib:/system/lib", run_dir, old_ld);
            else if (!strstr(old_ld, "/system/lib"))
                snprintf(new_ld, sizeof(new_ld), "%s:/vendor/lib:/system/lib", old_ld);
            else
                snprintf(new_ld, sizeof(new_ld), "%s", old_ld);
        } else {
            snprintf(new_ld, sizeof(new_ld), "%s:/vendor/lib:/system/lib", run_dir);
        }
        setenv("LD_LIBRARY_PATH", new_ld, 1);
    }
}

static int prepare_data(void)
{
    static const char *const dirs[] = {
        "image/dev", "image/sys/class/net", "image/data/dalvik-cache", "image/data/system",
        "image/data/data", "image/data/app", "image/data/misc", "image/data/app-lib",
        "image/data/app-private", "image/data/app-asec", "image/data/drm", "image/data/media",
        "image/data/resource-cache", "image/data/local/tmp", "image/storage/sdcard",
        "image/cache", "image/cache/recovery", "image/proc", "image/mnt/asec", "image/mnt/obb"
    };
    char src[PATH_LEN], dst[PATH_LEN];
    unsigned int i;
    mkdir_p(logs_dir);
    mkdir_p(runtime_dir);
    for (i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        ensure_home_dir(dirs[i]);
    if (strcmp(home_root, app_root) != 0) {
        snprintf(src, sizeof(src), "%s/image/system", app_root);
        snprintf(dst, sizeof(dst), "%s/image/system", home_root);
        unlink(dst);
        (void) symlink(src, dst);
        snprintf(src, sizeof(src), "%s/image/factory", app_root);
        snprintf(dst, sizeof(dst), "%s/image/factory", home_root);
        unlink(dst);
        (void) symlink(src, dst);
        snprintf(src, sizeof(src), "%s/image/default.prop", app_root);
        snprintf(dst, sizeof(dst), "%s/image/default.prop", home_root);
        if (file_exists(src)) {
            unlink(dst);
            (void) symlink(src, dst);
        }
    }
    snprintf(dst, sizeof(dst), "%s/image/data/local.prop", home_root);
    if (file_exists(dst))
        return 1;
    snprintf(src, sizeof(src), "%s/image/factory", home_root);
    snprintf(dst, sizeof(dst), "%s/image/data", home_root);
    return copy_tree(src, dst);
}

static int open_log_fd(const char *name, const char *kind)
{
    char cur[PATH_LEN], prev[PATH_LEN];
    snprintf(cur, sizeof(cur), "%s/%s.%s.txt", logs_dir, name, kind);
    snprintf(prev, sizeof(prev), "%s/%s.%s.prev.txt", logs_dir, name, kind);
    rename(cur, prev);
    return open(cur, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}

static pid_t start_proc(const char *name, const char *dir, const char *program, char *const argv[], const char *uid)
{
    char full[PATH_LEN];
    int out_fd, err_fd;
    pid_t pid;
    snprintf(full, sizeof(full), "%s/%s", dir, program);
    out_fd = open_log_fd(name, "out");
    err_fd = open_log_fd(name, "err");
    pid = fork();
    if (pid < 0) {
        if (out_fd >= 0) close(out_fd);
        if (err_fd >= 0) close(err_fd);
        return -1;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (out_fd >= 0) dup2(out_fd, STDOUT_FILENO);
        if (err_fd >= 0) dup2(err_fd, STDERR_FILENO);
        if (uid) {
            setenv("COMPAT_UID", uid, 1);
            setenv("COMPAT_GID", uid, 1);
        } else {
            unsetenv("COMPAT_UID");
            unsetenv("COMPAT_GID");
        }
        execv(full, argv);
        _exit(127);
    }
    if (out_fd >= 0) close(out_fd);
    if (err_fd >= 0) close(err_fd);
    if (child_count < 16)
        children[child_count++] = pid;
    return pid;
}

static void stop_all_children(void)
{
    int i;
    for (i = 0; i < child_count; i++) {
        if (children[i] > 0)
            kill(children[i], SIGTERM);
    }
    usleep(200000);
    for (i = 0; i < child_count; i++) {
        if (children[i] > 0) {
            kill(children[i], SIGKILL);
            waitpid(children[i], NULL, 0);
        }
    }
    child_count = 0;
}

static int send_unix_text(const char *sock_path, const char *text)
{
    struct sockaddr_un addr;
    int sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    size_t len = strlen(text);
    int ok = 0;
    if (sock < 0)
        return 0;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
    if (connect(sock, (struct sockaddr *) &addr, sizeof(addr)) == 0)
        ok = (send(sock, text, len, MSG_NOSIGNAL) == (ssize_t) len);
    close(sock);
    return ok;
}

static int create_power_sock(void)
{
    struct sockaddr_un addr;
    char path[108];
    int sock = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (sock < 0)
        return -1;
    snprintf(path, sizeof(path), "%s/power.sock", runtime_dir);
    unlink(path);
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    if (bind(sock, (struct sockaddr *) &addr, sizeof(addr)) != 0 || listen(sock, 8) != 0) {
        close(sock);
        return -1;
    }
    chmod(path, 0600);
    return sock;
}

static int wait_for_binder(void)
{
    char path[108];
    int i;
    snprintf(path, sizeof(path), "%s/binder.sock", runtime_dir);
    for (i = 0; i < 200; i++) {
        if (access(path, F_OK) == 0)
            return 1;
        usleep(50000);
    }
    return 0;
}

static int run_android(void)
{
    char *a_binder[] = { (char *) "binderd", NULL };
    char *a_sm[] = { (char *) "servicemanager", NULL };
    char *a_inst[] = { (char *) "installd", NULL };
    char *a_zyg[] = { (char *) "zygote", NULL };
    char *a_adb[] = { (char *) "adbd", NULL };
    char *a_mod[] = { (char *) "modemd", NULL };
    char *a_surf[] = { (char *) "surfaced", NULL };
    char *a_sys[] = { (char *) "app_process", (char *) "-Xrs", (char *) "-Xint:fast",
                      (char *) "/system/bin", (char *) "com.android.server.SystemServer", NULL };
    char cmd_path[PATH_LEN];
    int power_fd;
    pid_t p_surf, p_sys;

    snprintf(cmd_path, sizeof(cmd_path), "%s/image/cache/recovery/command", home_root);
    unlink(cmd_path);
    power_fd = create_power_sock();
    if (start_proc("binderd", run_dir, "binderd", a_binder, NULL) < 0) {
        if (power_fd >= 0) close(power_fd);
        return 1;
    }
    wait_for_binder();
    start_proc("servicemanager", run_dir, "servicemanager", a_sm, NULL);
    start_proc("installd", run_dir, "installd", a_inst, NULL);
    start_proc("zygote", run_dir, "zygote", a_zyg, NULL);
    start_proc("adbd", bin64_dir, "adbd", a_adb, NULL);
    start_proc("modemd", run_dir, "modemd", a_mod, NULL);
    p_surf = start_proc("surfaced", run_dir, "surfaced", a_surf, NULL);
    usleep(700000);
    p_sys = start_proc("sysproc", run_dir, "app_process", a_sys, "1000");
    if (p_surf < 0 || p_sys < 0) {
        if (power_fd >= 0) close(power_fd);
        return 1;
    }

    for (;;) {
        int status = 0;
        pid_t dead;
        if (power_fd >= 0) {
            struct pollfd pfd = { power_fd, POLLIN, 0 };
            if (poll(&pfd, 1, 100) > 0) {
                int cli = accept4(power_fd, NULL, NULL, SOCK_CLOEXEC);
                if (cli >= 0) {
                    char buf[64];
                    ssize_t n = recv(cli, buf, sizeof(buf) - 1, 0);
                    close(cli);
                    if (n > 0) {
                        buf[n] = 0;
                        close(power_fd);
                        if (!strncmp(buf, "shutdown", 8)) return RESULT_SHUTDOWN;
                        if (!strncmp(buf, "recovery", 8)) return RESULT_RECOVERY;
                        if (!strncmp(buf, "reboot", 6)) return RESULT_REBOOT;
                    }
                }
            }
        } else {
            usleep(100000);
        }
        dead = waitpid(-1, &status, WNOHANG);
        if (dead == p_surf) {
            if (power_fd >= 0) close(power_fd);
            return 0;
        }
        if (dead == p_sys) {
            if (power_fd >= 0) close(power_fd);
            return RESULT_CRASHED;
        }
    }
}

static int wipe_requested(void)
{
    char path[PATH_LEN], line[256];
    int wanted = 0;
    FILE *f;
    snprintf(path, sizeof(path), "%s/image/cache/recovery/command", home_root);
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (!wanted && fgets(line, sizeof(line), f))
        wanted = !strncmp(line, "--wipe_data", 11);
    fclose(f);
    unlink(path);
    return wanted;
}

static void factory_reset(void)
{
    char p1[PATH_LEN], p2[PATH_LEN];
    snprintf(p1, sizeof(p1), "%s/image/data", home_root);
    snprintf(p2, sizeof(p2), "%s/image/cache", home_root);
    if (!remove_contents(p1, 1) || !remove_contents(p2, 0))
        show_error("Factory reset could not remove every file.");
}

static void resolve_dirs(void)
{
    const char *appdir = getenv("APPDIR");
    const char *home = getenv("HOME");
    const char *env_home = getenv("ANDROIDPORT_HOME");
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (appdir && *appdir) {
        snprintf(app_root, sizeof(app_root), "%s/usr/share/androidport", appdir);
        snprintf(run_dir, sizeof(run_dir), "%s/usr/bin32", appdir);
        snprintf(bin64_dir, sizeof(bin64_dir), "%s/usr/bin", appdir);
    } else {
        char exe[PATH_LEN];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        char *slash;
        if (n > 0) {
            size_t len;
            exe[n] = 0;
            slash = strrchr(exe, '/');
            if (slash)
                *slash = 0;
            len = strlen(exe);
            if (len > 13 && !strcmp(exe + len - 13, "/output/bin64"))
                exe[len - 13] = 0;
            snprintf(app_root, sizeof(app_root), "%s", exe);
        } else {
            snprintf(app_root, sizeof(app_root), ".");
        }
        snprintf(run_dir, sizeof(run_dir), "%s/output/run", app_root);
        snprintf(bin64_dir, sizeof(bin64_dir), "%s/output/bin64", app_root);
    }
    if (getenv("ANDROID_RUN"))
        snprintf(run_dir, sizeof(run_dir), "%s", getenv("ANDROID_RUN"));
    if (getenv("ANDROID_BIN64"))
        snprintf(bin64_dir, sizeof(bin64_dir), "%s", getenv("ANDROID_BIN64"));
    if (env_home && *env_home)
        snprintf(home_root, sizeof(home_root), "%s", env_home);
    else if (appdir && *appdir && home && *home)
        snprintf(home_root, sizeof(home_root), "%s/.local/share/AndroidPort", home);
    else
        snprintf(home_root, sizeof(home_root), "%s", app_root);
    snprintf(logs_dir, sizeof(logs_dir), "%s/logs", home_root);
    if (xdg && *xdg)
        snprintf(runtime_dir, sizeof(runtime_dir), "%s/androidport", xdg);
    else
        snprintf(runtime_dir, sizeof(runtime_dir), "/tmp/androidport-%u", (unsigned int) getuid());
    mkdir_p(runtime_dir);
    chmod(runtime_dir, 0700);
}

int main(int argc, char **argv)
{
    char lock_path[PATH_LEN], check1[PATH_LEN], check2[PATH_LEN], apk_abs[PATH_MAX];
    int lock_fd, has_apk = 0, ret = 0, crash_count = 0;
    signal(SIGPIPE, SIG_IGN);
    resolve_dirs();

    if (argc > 1 && !strcmp(argv[1], "--settings")) {
        char prog[PATH_LEN];
        char *sargv[] = { (char *) "settings", NULL };
        setup_environment();
        snprintf(prog, sizeof(prog), "%s/settings", bin64_dir);
        execv(prog, sargv);
        return 1;
    }
    if (argc > 1 && (!strcmp(argv[1], "--call") || !strcmp(argv[1], "--hangup"))) {
        char sock[PATH_LEN], text[256];
        snprintf(sock, sizeof(sock), "%s/socket/modemd", runtime_dir);
        if (!strcmp(argv[1], "--call") && argc > 2)
            snprintf(text, sizeof(text), "call %s%s%s\n", argv[2], argc > 3 ? " " : "", argc > 3 ? argv[3] : "");
        else
            snprintf(text, sizeof(text), "hangup\n");
        if (!send_unix_text(sock, text))
            show_error("Android is not running. Start AndroidPort first, then try again.");
        return 0;
    }

    if (argc > 1) {
        size_t len = strlen(argv[1]);
        if (len > 4 && !strcasecmp(argv[1] + len - 4, ".apk") && realpath(argv[1], apk_abs))
            has_apk = 1;
    }

    snprintf(lock_path, sizeof(lock_path), "%s/singleton.lock", runtime_dir);
    lock_fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock_fd >= 0 && flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        char sock[PATH_LEN];
        snprintf(sock, sizeof(sock), "%s/install.sock", runtime_dir);
        send_unix_text(sock, has_apk ? apk_abs : "focus");
        close(lock_fd);
        return 0;
    }

    snprintf(check1, sizeof(check1), "%s/app_process", run_dir);
    snprintf(check2, sizeof(check2), "%s/image/system/framework/framework.jar", app_root);
    if (!file_exists(check1) || !file_exists(check2)) {
        show_error("Android files were not found.");
        return 1;
    }

    setup_environment();
    if (has_apk)
        setenv("ANDROID_INSTALL", apk_abs, 1);
    else
        unsetenv("ANDROID_INSTALL");

    for (;;) {
        if (!prepare_data()) {
            show_error("Failed to prepare first-boot data.");
            return 1;
        }
        apply_screen();
        write_hardware();
        write_proc_version();
        ret = run_android();
        stop_all_children();
        unsetenv("ANDROID_INSTALL");
        if (ret == RESULT_REBOOT || ret == RESULT_RECOVERY) {
            if (ret == RESULT_RECOVERY && wipe_requested())
                factory_reset();
            crash_count = 0;
        } else if (ret != RESULT_CRASHED || crash_count++ >= RESTART_LIMIT) {
            break;
        }
        usleep(1500000);
    }

    if (ret == RESULT_SHUTDOWN)
        ret = 0;
    if (ret)
        show_error("Android failed to start. Check the logs folder.");
    if (lock_fd >= 0)
        close(lock_fd);
    return ret;
}
