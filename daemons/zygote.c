#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

#define MAX_ARGS 256
#define LINE_BUF_SIZE 1024
#define EXTRA_ARGS 8

int init_process(void);
int spawn_process(const char *const *argList, int itemCount, const char *uid, const char *gid);

static int read_line(int fd, char *line, int span)
{
    int n = 0;
    for (;;) {
        char c;
        if (read(fd, &c, 1) != 1)
            return -1;
        if (c == '\n') {
            line[n] = 0;
            return n;
        }
        if (n >= span - 1)
            return -1;
        line[n++] = c;
    }
}

static const char *val(const char *argStr, const char *prefix)
{
    size_t span = strlen(prefix);
    return strncmp(argStr, prefix, span) == 0 ? argStr + span : NULL;
}

static int start(char lines[][LINE_BUF_SIZE], int itemCount)
{
    static char itemName[LINE_BUF_SIZE + 16];
    const char *argList[MAX_ARGS + EXTRA_ARGS];
    const char *uid = "0";
    const char *gid = "0";
    const char *procName = NULL;
    const char *v;
    int i;
    int n = 0;
    for (i = 0; i < itemCount && !strncmp(lines[i], "--", 2); i++) {
        if ((v = val(lines[i], "--setuid=")) != NULL)
            uid = v;
        else if ((v = val(lines[i], "--setgid=")) != NULL)
            gid = v;
        else if ((v = val(lines[i], "--nice-name=")) != NULL)
            procName = v;
    }
    if (i >= itemCount)
        return -1;
    argList[n++] = "-Xrs";
    argList[n++] = "-Xint:fast";
    argList[n++] = "/system/bin";
    if (procName) {
        strcpy(itemName, "--nice-name=");
        strcat(itemName, procName);
        argList[n++] = itemName;
    }
    for (; i < itemCount; i++)
        argList[n++] = lines[i];
    return spawn_process(argList, n, uid, gid);
}

static void write_pid(int fd, int pid)
{
    unsigned char response[5];
    uint32_t val_ = (uint32_t) pid;
    response[0] = (unsigned char) (val_ >> 24);
    response[1] = (unsigned char) (val_ >> 16);
    response[2] = (unsigned char) (val_ >> 8);
    response[3] = (unsigned char) val_;
    response[4] = 1;
    write(fd, response, sizeof(response));
}

static void serve_client(int fd)
{
    static char lines[MAX_ARGS][LINE_BUF_SIZE];
    char first[32];
    for (;;) {
        int itemCount;
        int i;
        if (read_line(fd, first, sizeof(first)) < 0)
            return;
        itemCount = atoi(first);
        if (itemCount <= 0 || itemCount > MAX_ARGS)
            return;
        for (i = 0; i < itemCount; i++) {
            if (read_line(fd, lines[i], LINE_BUF_SIZE) < 0)
                return;
        }
        write_pid(fd, start(lines, itemCount));
    }
}

int main(void)
{
    struct sockaddr_un addr;
    int listenSock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listenSock < 0 || init_process())
        return 1;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, "/dev/socket/zygote");
    if (bind(listenSock, (struct sockaddr *) &addr, sizeof(addr)) || listen(listenSock, 4))
        return 2;
    for (;;) {
        int fd = accept(listenSock, NULL, NULL);
        if (fd < 0)
            return 3;
        serve_client(fd);
        close(fd);
    }
}
