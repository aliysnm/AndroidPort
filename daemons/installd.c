#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#define MAX_CMD_LEN 4096

static int read_full(int fd, void *buf, int span)
{
    char *loc = (char *) buf;
    while (span > 0) {
        int n = read(fd, loc, span);
        if (n <= 0)
            return -1;
        loc += n;
        span -= n;
    }
    return 0;
}

static int write_full(int fd, const void *buf, int span)
{
    const char *loc = (const char *) buf;
    while (span > 0) {
        int n = write(fd, loc, span);
        if (n <= 0)
            return -1;
        loc += n;
        span -= n;
    }
    return 0;
}

static int valid_pkg_name(const char *itemName)
{
    return itemName && *itemName && !strchr(itemName, '/') && !strchr(itemName, '\\') && strcmp(itemName, ".") && strcmp(itemName, "..");
}

static void dirPath(const char *file_path)
{
    mkdir(file_path, 0755);
}

static void clear_dir(const char *file_path, int depth)
{
    DIR *d = opendir(file_path);
    struct dirent *g;
    if (!d)
        return;
    while ((g = readdir(d)) != NULL) {
        char alt[1024];
        struct stat s;
        if (!strcmp(g->d_name, ".") || !strcmp(g->d_name, ".."))
            continue;
        snprintf(alt, sizeof(alt), "%s/%s", file_path, g->d_name);
        if (depth < 16 && stat(alt, &s) == 0 && S_ISDIR(s.st_mode)) {
            clear_dir(alt, depth + 1);
            rmdir(alt);
        } else {
            unlink(alt);
        }
    }
    closedir(d);
}

static void data_dir(char *file_path, size_t span, const char *pkg, int userId)
{
    if (userId)
        snprintf(file_path, span, "/data/user/%d/%s", userId, pkg);
    else
        snprintf(file_path, span, "/data/data/%s", pkg);
}

static int ctor(const char *pkg, int userId, unsigned int uid, unsigned int gid)
{
    char file_path[512];
    if (!valid_pkg_name(pkg))
        return -1;
    if (userId) {
        dirPath("/data/user");
        snprintf(file_path, sizeof(file_path), "/data/user/%d", userId);
        dirPath(file_path);
    }
    data_dir(file_path, sizeof(file_path), pkg, userId);
    dirPath(file_path);
    chown(file_path, uid, gid);
    strncat(file_path, "/lib", sizeof(file_path) - strlen(file_path) - 1);
    dirPath(file_path);
    return 0;
}

static int remove_pkg(const char *pkg, int userId, int remove_dir)
{
    char file_path[512];
    if (!valid_pkg_name(pkg))
        return -1;
    data_dir(file_path, sizeof(file_path), pkg, userId);
    clear_dir(file_path, 0);
    if (remove_dir)
        rmdir(file_path);
    return 0;
}

static int clear_cache(const char *pkg)
{
    char file_path[512];
    if (!valid_pkg_name(pkg))
        return -1;
    snprintf(file_path, sizeof(file_path), "/data/data/%s/cache", pkg);
    clear_dir(file_path, 0);
    return 0;
}

static long long file_size(const char *file_path)
{
    struct stat s;
    return stat(file_path, &s) == 0 && !S_ISDIR(s.st_mode) ? s.st_size : 0;
}

static long long tree_size(const char *file_path, int depth)
{
    DIR *d = opendir(file_path);
    struct dirent *g;
    long long total = 0;
    if (!d)
        return file_size(file_path);
    while ((g = readdir(d)) != NULL) {
        char alt[1024];
        if (!strcmp(g->d_name, ".") || !strcmp(g->d_name, ".."))
            continue;
        snprintf(alt, sizeof(alt), "%s/%s", file_path, g->d_name);
        if (depth < 16)
            total += tree_size(alt, depth + 1);
    }
    closedir(d);
    return total;
}

static long long code_size(const char *apk, const char *libs)
{
    char cached[1024];
    long long total = 0;
    size_t i, n;
    if (!strncmp(libs, "/data/", 6))
        total += tree_size(libs, 0);
    if (strncmp(apk, "/data/", 6))
        return total;
    total += file_size(apk);
    n = (size_t) snprintf(cached, sizeof(cached), "/data/dalvik-cache/%s@classes.dex", apk + 1);
    for (i = strlen("/data/dalvik-cache/"); i < n && i < sizeof(cached); i++)
        if (cached[i] == '/')
            cached[i] = '@';
    return total + file_size(cached);
}

static void get_size(const char *pkg, int userId, const char *apk, const char *libs, char *response, size_t span)
{
    char base[512];
    long long code, data = 0, cache = 0;
    DIR *d;
    struct dirent *g;
    if (!valid_pkg_name(pkg)) {
        snprintf(response, span, "-1 0 0 0 0");
        return;
    }
    code = code_size(apk, libs);
    data_dir(base, sizeof(base), pkg, userId);
    d = opendir(base);
    while (d && (g = readdir(d)) != NULL) {
        char alt[1024];
        if (!strcmp(g->d_name, ".") || !strcmp(g->d_name, ".."))
            continue;
        snprintf(alt, sizeof(alt), "%s/%s", base, g->d_name);
        if (!strcmp(g->d_name, "lib"))
            code += tree_size(alt, 0);
        else if (!strcmp(g->d_name, "cache"))
            cache += tree_size(alt, 0);
        else
            data += tree_size(alt, 0);
    }
    if (d)
        closedir(d);
    snprintf(response, span, "0 %lld %lld %lld 0", code, data, cache);
}

static void handleMsg(char *run_command, char *response, size_t span)
{
    char *p[8] = { 0 };
    int n = 0;
    int retVal = 0;
    char *chunk, *remaining = NULL;
    for (chunk = strtok_r(run_command, " ", &remaining); chunk && n < 8; chunk = strtok_r(NULL, " ", &remaining))
        p[n++] = chunk;
    if (!n) {
        snprintf(response, span, "-1");
        return;
    }
    if (!strcmp(p[0], "install") && n >= 4) {
        retVal = ctor(p[1], 0, (unsigned int) atoi(p[2]), (unsigned int) atoi(p[3]));
    } else if (!strcmp(p[0], "fixuid") && n >= 4) {
        retVal = ctor(p[1], 0, (unsigned int) atoi(p[2]), (unsigned int) atoi(p[3]));
    } else if (!strcmp(p[0], "mkuserdata") && n >= 4) {
        retVal = ctor(p[1], atoi(p[3]), (unsigned int) atoi(p[2]), (unsigned int) atoi(p[2]));
    } else if (!strcmp(p[0], "remove") && n >= 3) {
        retVal = remove_pkg(p[1], atoi(p[2]), 1);
    } else if (!strcmp(p[0], "rmuserdata") && n >= 3) {
        retVal = remove_pkg(p[1], atoi(p[2]), 0);
    } else if (!strcmp(p[0], "rmcache") && n >= 2) {
        retVal = clear_cache(p[1]);
    } else if (!strcmp(p[0], "getsize") && n >= 5) {
        get_size(p[1], atoi(p[2]), p[3], p[4], response, span);
        return;
    }
    snprintf(response, span, "%d", retVal);
}

static void *handle_client(void *payload)
{
    int fd = (int) (intptr_t) payload;
    for (;;) {
        char run_command[MAX_CMD_LEN + 1];
        char response[128];
        unsigned short span;
        if (read_full(fd, &span, sizeof(span)) || span == 0 || span > MAX_CMD_LEN || read_full(fd, run_command, span))
            break;
        run_command[span] = 0;
        handleMsg(run_command, response, sizeof(response));
        span = (unsigned short) strlen(response);
        if (write_full(fd, &span, sizeof(span)) || write_full(fd, response, span))
            break;
    }
    close(fd);
    return NULL;
}

int main(void)
{
    struct sockaddr_un addr;
    int listenSock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listenSock < 0)
        return 1;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, "/dev/socket/installd");
    dirPath("/data/data");
    dirPath("/data/dalvik-cache");
    if (bind(listenSock, (struct sockaddr *) &addr, sizeof(addr)) || listen(listenSock, 4))
        return 2;
    for (;;) {
        pthread_t thread;
        int fd = accept(listenSock, NULL, NULL);
        if (fd < 0)
            return 3;
        if (pthread_create(&thread, NULL, handle_client, (void *) (intptr_t) fd))
            close(fd);
        else
            pthread_detach(thread);
    }
}
