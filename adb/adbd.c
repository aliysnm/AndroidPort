#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/bn.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/sha.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "paths.h"
#include "keys.h"

#define A_SYNC 0x434e5953u
#define A_CNXN 0x4e584e43u
#define A_AUTH 0x48545541u
#define A_OPEN 0x4e45504fu
#define A_OKAY 0x59414b4fu
#define A_CLSE 0x45534c43u
#define A_WRTE 0x45545257u

#define A_VERSION 0x01000000u
#define MAX_PAYLOAD 65536
#define AUTH_TOKEN 1
#define AUTH_SIGNATURE 2
#define AUTH_RSAPUBLICKEY 3

#define ID_STAT 0x54415453u
#define ID_LIST 0x5453494cu
#define ID_SEND 0x444e4553u
#define ID_RECV 0x56434552u
#define ID_DENT 0x544e4544u
#define ID_DATA 0x41544144u
#define ID_DONE 0x454e4f44u
#define ID_OKAY 0x59414b4fu
#define ID_FAIL 0x4c494146u

#define SHELL_STDIN 0
#define SHELL_STDOUT 1
#define SHELL_STDERR 2
#define SHELL_EXIT 3
#define SHELL_CLOSE_STDIN 4

typedef struct {
    uint32_t command;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t data_length;
    uint32_t data_check;
    uint32_t magic;
} AdbHeader;

typedef struct Client Client;
typedef struct Stream Stream;

struct Stream {
    uint32_t local_id;
    uint32_t remote_id;
    int pipe_in;
    int pipe_out;
    int pipe_err;
    pid_t child_pid;
    int v2;
    int is_sync;
    int sync_fd;
    int closed;
    Client *client;
    Stream *next;
};

struct Client {
    int sock;
    pthread_mutex_t write_lock;
    pthread_mutex_t stream_lock;
    Stream *streams;
    uint32_t next_id;
    unsigned char token[20];
    int authed;
    int closed;
};

static pthread_mutex_t hist_lock = PTHREAD_MUTEX_INITIALIZER;
static int listen_sock = -1;

static uint32_t calc_checksum(const unsigned char *data, uint32_t len)
{
    uint32_t sum = 0, i;
    for (i = 0; i < len; i++)
        sum += data[i];
    return sum;
}

static int adb_is_disabled(void)
{
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s/data/misc/adb/disabled", image_root);
    return access(path, F_OK) == 0;
}

static void log_history(const char *event)
{
    char dir[PATH_LEN], path[PATH_LEN], ts[32];
    time_t now = time(NULL);
    struct tm t;
    FILE *f;
    localtime_r(&now, &t);
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &t);
    pthread_mutex_lock(&hist_lock);
    snprintf(dir, sizeof(dir), "%s/data/misc/adb", image_root);
    mkdir(dir, 0755);
    snprintf(path, sizeof(path), "%s/history.log", dir);
    f = fopen(path, "ab");
    if (f) {
        fprintf(f, "%s\t%s\n", ts, event);
        fclose(f);
    }
    pthread_mutex_unlock(&hist_lock);
}

static int read_exact(int fd, void *buf, size_t len)
{
    unsigned char *p = (unsigned char *) buf;
    while (len > 0) {
        ssize_t n = recv(fd, p, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        p += (size_t) n;
        len -= (size_t) n;
    }
    return 1;
}

static int write_exact(int fd, const void *buf, size_t len)
{
    const unsigned char *p = (const unsigned char *) buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        p += (size_t) n;
        len -= (size_t) n;
    }
    return 1;
}

static int send_packet(Client *c, uint32_t cmd, uint32_t a0, uint32_t a1, const void *data, uint32_t len)
{
    AdbHeader h;
    int ok;
    h.command = cmd;
    h.arg0 = a0;
    h.arg1 = a1;
    h.data_length = len;
    h.data_check = len ? calc_checksum((const unsigned char *) data, len) : 0;
    h.magic = cmd ^ 0xffffffffu;
    pthread_mutex_lock(&c->write_lock);
    ok = write_exact(c->sock, &h, sizeof(h));
    if (ok && len > 0)
        ok = write_exact(c->sock, data, len);
    pthread_mutex_unlock(&c->write_lock);
    return ok;
}

static int verify_rsa_blob(const unsigned char *blob, const unsigned char *token, const unsigned char *sig, size_t sig_len)
{
    uint32_t words;
    unsigned char mod_be[256];
    uint32_t exp_val;
    RSA *rsa;
    BIGNUM *n_bn, *e_bn;
    int i, ok;
    if (sig_len != 256)
        return 0;
    memcpy(&words, blob, 4);
    if (words != 64)
        return 0;
    for (i = 0; i < 256; i++)
        mod_be[i] = blob[8 + 255 - i];
    memcpy(&exp_val, blob + 520, 4);
    rsa = RSA_new();
    n_bn = BN_bin2bn(mod_be, 256, NULL);
    e_bn = BN_new();
    if (!rsa || !n_bn || !e_bn || !BN_set_word(e_bn, exp_val)) {
        BN_free(n_bn);
        BN_free(e_bn);
        RSA_free(rsa);
        return 0;
    }
    RSA_set0_key(rsa, n_bn, e_bn, NULL);
    ok = RSA_verify(NID_sha1, token, 20, sig, (unsigned int) sig_len, rsa) == 1;
    RSA_free(rsa);
    return ok;
}

static int check_known_keys(const unsigned char *token, const unsigned char *sig, size_t sig_len)
{
    char path[PATH_LEN], line[2048];
    unsigned char blob[KEY_BLOB];
    FILE *f;
    snprintf(path, sizeof(path), "%s/data/misc/adb/adb_keys", image_root);
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (fgets(line, sizeof(line), f)) {
        if (decode_key(line, blob) && verify_rsa_blob(blob, token, sig, sig_len)) {
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

static int prompt_allow_key(const char *fp, const char *owner)
{
    char msg[512];
    pid_t pid;
    int status = 0;
    snprintf(msg, sizeof(msg), "Allow USB debugging from %s?\n\nRSA fingerprint:\n%s", owner, fp);
    pid = fork();
    if (pid == 0) {
        execlp("zenity", "zenity", "--question", "--title=Android - USB debugging", "--text", msg, NULL);
        execlp("kdialog", "kdialog", "--yesno", msg, "--title", "Android - USB debugging", NULL);
        _exit(0);
    }
    if (pid < 0)
        return 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int handle_pubkey(const char *text, size_t len)
{
    char copy[2048], fp[64], dir[PATH_LEN], path[PATH_LEN];
    unsigned char blob[KEY_BLOB];
    const char *owner;
    FILE *f;
    if (len >= sizeof(copy))
        len = sizeof(copy) - 1;
    memcpy(copy, text, len);
    copy[len] = 0;
    copy[strcspn(copy, "\r\n")] = 0;
    if (!decode_key(copy, blob) || !fingerprint(blob, fp, sizeof(fp)))
        return 0;
    owner = strchr(copy, ' ');
    owner = (owner && owner[1]) ? owner + 1 : "unknown";
    if (!prompt_allow_key(fp, owner))
        return 0;
    snprintf(dir, sizeof(dir), "%s/data/misc/adb", image_root);
    mkdir(dir, 0755);
    snprintf(path, sizeof(path), "%s/adb_keys", dir);
    f = fopen(path, "ab");
    if (f) {
        fprintf(f, "%s\n", copy);
        fclose(f);
    }
    log_history("ADB key authorized");
    return 1;
}

static void send_banner(Client *c)
{
    char path[PATH_LEN], line[160], model[64] = "AndroidPort", banner[256];
    FILE *f;
    snprintf(path, sizeof(path), "%s/data/hardware.prop", image_root);
    f = fopen(path, "rb");
    while (f && fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "ro.product.model=", 17)) {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(model, sizeof(model), "%s", line + 17);
            break;
        }
    }
    if (f)
        fclose(f);
    snprintf(banner, sizeof(banner), "device::ro.product.name=AndroidPort;ro.product.model=%s;features=shell_v2,cmd", model);
    send_packet(c, A_CNXN, A_VERSION, MAX_PAYLOAD, banner, (uint32_t) strlen(banner));
    log_history("Connected");
}

static void send_v2_packet(Stream *s, unsigned char id, const void *data, uint32_t len)
{
    unsigned char buf[MAX_PAYLOAD];
    if (len + 5 > sizeof(buf))
        len = (uint32_t) sizeof(buf) - 5;
    buf[0] = id;
    memcpy(buf + 1, &len, 4);
    if (len > 0)
        memcpy(buf + 5, data, len);
    send_packet(s->client, A_WRTE, s->local_id, s->remote_id, buf, len + 5);
}

static void *shell_reader_thread(void *arg)
{
    Stream *s = (Stream *) arg;
    unsigned char buf[16384];
    int status = 0;
    for (;;) {
        struct pollfd pfds[2];
        int nfds = 0;
        if (s->pipe_out >= 0) {
            pfds[nfds].fd = s->pipe_out;
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (s->pipe_err >= 0) {
            pfds[nfds].fd = s->pipe_err;
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (nfds == 0)
            break;
        if (poll(pfds, (nfds_t) nfds, 200) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        for (int i = 0; i < nfds; i++) {
            if (pfds[i].revents & (POLLIN | POLLHUP)) {
                ssize_t n = read(pfds[i].fd, buf, sizeof(buf));
                if (n > 0) {
                    if (s->v2)
                        send_v2_packet(s, pfds[i].fd == s->pipe_err ? SHELL_STDERR : SHELL_STDOUT, buf, (uint32_t) n);
                    else
                        send_packet(s->client, A_WRTE, s->local_id, s->remote_id, buf, (uint32_t) n);
                } else {
                    close(pfds[i].fd);
                    if (pfds[i].fd == s->pipe_out) s->pipe_out = -1;
                    if (pfds[i].fd == s->pipe_err) s->pipe_err = -1;
                }
            }
        }
    }
    if (s->child_pid > 0) {
        while (waitpid(s->child_pid, &status, 0) < 0 && errno == EINTR) {
        }
        s->child_pid = 0;
    }
    if (s->v2) {
        unsigned char code = (unsigned char) (WIFEXITED(status) ? WEXITSTATUS(status) : 1);
        send_v2_packet(s, SHELL_EXIT, &code, 1);
    }
    send_packet(s->client, A_CLSE, s->local_id, s->remote_id, NULL, 0);
    return NULL;
}

static void start_shell_stream(Stream *s, const char *cmd, int v2)
{
    int pin[2], pout[2], perr[2];
    char prog[PATH_LEN];
    const char *bin64 = getenv("ANDROID_BIN64");
    pid_t pid;
    pthread_t th;
    if (pipe2(pin, O_CLOEXEC) != 0 || pipe2(pout, O_CLOEXEC) != 0)
        return;
    perr[0] = perr[1] = -1;
    if (v2 && pipe2(perr, O_CLOEXEC) != 0) {
        close(pin[0]); close(pin[1]); close(pout[0]); close(pout[1]);
        return;
    }
    if (bin64 && *bin64)
        snprintf(prog, sizeof(prog), "%s/adbsh", bin64);
    else
        snprintf(prog, sizeof(prog), "%s/adbsh", run_dir);
    pid = fork();
    if (pid == 0) {
        setsid();
        dup2(pin[0], STDIN_FILENO);
        dup2(pout[1], STDOUT_FILENO);
        dup2(v2 ? perr[1] : pout[1], STDERR_FILENO);
        close(pin[0]); close(pin[1]);
        close(pout[0]); close(pout[1]);
        if (v2) { close(perr[0]); close(perr[1]); }
        if (cmd && *cmd) {
            char *argv[] = { (char *) "adbsh", (char *) "-c", (char *) cmd, NULL };
            execv(prog, argv);
        } else {
            char *argv[] = { (char *) "adbsh", (char *) "-i", NULL };
            execv(prog, argv);
        }
        _exit(127);
    }
    close(pin[0]);
    close(pout[1]);
    if (v2) close(perr[1]);
    s->pipe_in = pin[1];
    s->pipe_out = pout[0];
    s->pipe_err = v2 ? perr[0] : -1;
    s->child_pid = pid;
    s->v2 = v2;
    if (pthread_create(&th, NULL, shell_reader_thread, s) == 0)
        pthread_detach(th);
}

static void sync_reply(Stream *s, uint32_t id, const void *data, uint32_t len)
{
    unsigned char buf[65544];
    memcpy(buf, &id, 4);
    memcpy(buf + 4, &len, 4);
    if (len > 0 && len <= 65536)
        memcpy(buf + 8, data, len);
    send_packet(s->client, A_WRTE, s->local_id, s->remote_id, buf, 8 + len);
}

static void *sync_thread(void *arg)
{
    Stream *s = (Stream *) arg;
    for (;;) {
        uint32_t id = 0, len = 0;
        char path[PATH_LEN], norm[PATH_LEN], host[PATH_LEN];
        if (!read_exact(s->pipe_out, &id, 4) || !read_exact(s->pipe_out, &len, 4))
            break;
        if (id == ID_STAT) {
            uint32_t resp[4] = { ID_STAT, 0, 0, 0 };
            struct stat st;
            if (len >= sizeof(path) || !read_exact(s->pipe_out, path, len)) break;
            path[len] = 0;
            if (normalize_path("/", path, norm)) {
                host_path(norm, host, sizeof(host));
                if (stat(host, &st) == 0) {
                    resp[1] = (uint32_t) st.st_mode;
                    resp[2] = (uint32_t) st.st_size;
                    resp[3] = (uint32_t) st.st_mtime;
                }
            }
            send_packet(s->client, A_WRTE, s->local_id, s->remote_id, resp, sizeof(resp));
        } else if (id == ID_LIST) {
            DIR *d;
            struct dirent *ent;
            uint32_t done[5] = { ID_DONE, 0, 0, 0, 0 };
            if (len >= sizeof(path) || !read_exact(s->pipe_out, path, len)) break;
            path[len] = 0;
            if (normalize_path("/", path, norm)) {
                host_path(norm, host, sizeof(host));
                d = opendir(host);
                while (d && (ent = readdir(d)) != NULL) {
                    char child[PATH_LEN];
                    struct stat st;
                    uint32_t dent[5];
                    unsigned char pkt[512];
                    uint32_t nlen = (uint32_t) strlen(ent->d_name);
                    snprintf(child, sizeof(child), "%s/%s", host, ent->d_name);
                    memset(&st, 0, sizeof(st));
                    stat(child, &st);
                    dent[0] = ID_DENT;
                    dent[1] = (uint32_t) st.st_mode;
                    dent[2] = (uint32_t) st.st_size;
                    dent[3] = (uint32_t) st.st_mtime;
                    dent[4] = nlen;
                    memcpy(pkt, dent, 20);
                    memcpy(pkt + 20, ent->d_name, nlen);
                    send_packet(s->client, A_WRTE, s->local_id, s->remote_id, pkt, 20 + nlen);
                }
                if (d) closedir(d);
            }
            send_packet(s->client, A_WRTE, s->local_id, s->remote_id, done, sizeof(done));
        } else if (id == ID_RECV) {
            int fd;
            unsigned char chunk[32768];
            ssize_t r;
            if (len >= sizeof(path) || !read_exact(s->pipe_out, path, len)) break;
            path[len] = 0;
            if (!normalize_path("/", path, norm)) {
                sync_reply(s, ID_FAIL, "invalid path", 12);
                continue;
            }
            host_path(norm, host, sizeof(host));
            fd = open(host, O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                sync_reply(s, ID_FAIL, "open failed", 11);
                continue;
            }
            while ((r = read(fd, chunk, sizeof(chunk))) > 0)
                sync_reply(s, ID_DATA, chunk, (uint32_t) r);
            close(fd);
            sync_reply(s, ID_DONE, NULL, 0);
        } else if (id == ID_SEND) {
            char *comma;
            int fd = -1;
            char tmp[PATH_LEN];
            if (len >= sizeof(path) || !read_exact(s->pipe_out, path, len)) break;
            path[len] = 0;
            comma = strrchr(path, ',');
            if (comma) *comma = 0;
            if (!normalize_path("/", path, norm) || !writable_path(norm)) {
                sync_reply(s, ID_FAIL, "read-only path", 14);
                break;
            }
            host_path(norm, host, sizeof(host));
            snprintf(tmp, sizeof(tmp), "%s.adbpart", host);
            fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            for (;;) {
                uint32_t cid = 0, clen = 0;
                unsigned char buf[65536];
                if (!read_exact(s->pipe_out, &cid, 4) || !read_exact(s->pipe_out, &clen, 4))
                    break;
                if (cid == ID_DATA) {
                    if (clen > sizeof(buf) || !read_exact(s->pipe_out, buf, clen)) break;
                    if (fd >= 0) (void) write(fd, buf, clen);
                } else if (cid == ID_DONE) {
                    if (fd >= 0) {
                        close(fd);
                        rename(tmp, host);
                        sync_reply(s, ID_OKAY, NULL, 0);
                    } else {
                        sync_reply(s, ID_FAIL, "write failed", 12);
                    }
                    break;
                } else {
                    break;
                }
            }
        } else {
            break;
        }
    }
    close(s->pipe_out);
    send_packet(s->client, A_CLSE, s->local_id, s->remote_id, NULL, 0);
    return NULL;
}

static Stream *find_stream(Client *c, uint32_t local_id)
{
    Stream *s;
    pthread_mutex_lock(&c->stream_lock);
    for (s = c->streams; s; s = s->next) {
        if (s->local_id == local_id) {
            pthread_mutex_unlock(&c->stream_lock);
            return s;
        }
    }
    pthread_mutex_unlock(&c->stream_lock);
    return NULL;
}

static void close_stream(Client *c, Stream *s)
{
    if (!s || s->closed)
        return;
    s->closed = 1;
    if (s->pipe_in >= 0) {
        close(s->pipe_in);
        s->pipe_in = -1;
    }
    if (s->child_pid > 0)
        kill(-s->child_pid, SIGKILL);
    (void) c;
}

static void handle_open(Client *c, uint32_t remote_id, const char *dest)
{
    Stream *s = (Stream *) calloc(1, sizeof(*s));
    if (!s)
        return;
    s->pipe_in = -1;
    s->pipe_out = -1;
    s->pipe_err = -1;
    s->client = c;
    s->remote_id = remote_id;
    pthread_mutex_lock(&c->stream_lock);
    s->local_id = ++c->next_id;
    s->next = c->streams;
    c->streams = s;
    pthread_mutex_unlock(&c->stream_lock);

    if (!strncmp(dest, "shell", 5)) {
        const char *colon = strchr(dest, ':');
        int v2 = strstr(dest, "v2") != NULL;
        send_packet(c, A_OKAY, s->local_id, remote_id, NULL, 0);
        start_shell_stream(s, colon ? colon + 1 : "", v2);
        log_history(colon && colon[1] ? colon + 1 : "shell");
    } else if (!strncmp(dest, "exec:", 5)) {
        send_packet(c, A_OKAY, s->local_id, remote_id, NULL, 0);
        start_shell_stream(s, dest + 5, 0);
        log_history(dest + 5);
    } else if (!strcmp(dest, "sync:")) {
        int sv[2];
        pthread_t th;
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0) {
            s->is_sync = 1;
            s->pipe_in = sv[0];
            s->pipe_out = sv[1];
            send_packet(c, A_OKAY, s->local_id, remote_id, NULL, 0);
            if (pthread_create(&th, NULL, sync_thread, s) == 0)
                pthread_detach(th);
        } else {
            send_packet(c, A_CLSE, 0, remote_id, NULL, 0);
        }
    } else if (!strncmp(dest, "reboot:", 7)) {
        const char *reason = dest + 7;
        send_packet(c, A_OKAY, s->local_id, remote_id, NULL, 0);
        if (!strcmp(reason, "recovery"))
            power_request("recovery");
        else if (!strcmp(reason, "poweroff") || !strcmp(reason, "shutdown"))
            power_request("shutdown");
        else
            power_request("reboot");
        send_packet(c, A_CLSE, s->local_id, remote_id, NULL, 0);
    } else if (!strcmp(dest, "root:")) {
        const char *msg = "adbd is already running as root\n";
        send_packet(c, A_OKAY, s->local_id, remote_id, NULL, 0);
        send_packet(c, A_WRTE, s->local_id, remote_id, msg, (uint32_t) strlen(msg));
        send_packet(c, A_CLSE, s->local_id, remote_id, NULL, 0);
    } else {
        send_packet(c, A_CLSE, 0, remote_id, NULL, 0);
    }
}

static void *client_thread(void *arg)
{
    int sock = (int) (intptr_t) arg;
    Client c;
    unsigned char *payload = (unsigned char *) malloc(MAX_PAYLOAD + 1);
    memset(&c, 0, sizeof(c));
    c.sock = sock;
    pthread_mutex_init(&c.write_lock, NULL);
    pthread_mutex_init(&c.stream_lock, NULL);
    while (payload && !adb_is_disabled()) {
        AdbHeader h;
        if (!read_exact(sock, &h, sizeof(h)))
            break;
        if (h.magic != (h.command ^ 0xffffffffu) || h.data_length > MAX_PAYLOAD)
            break;
        if (h.data_length > 0 && !read_exact(sock, payload, h.data_length))
            break;
        payload[h.data_length] = 0;
        if (h.command == A_CNXN) {
            RAND_bytes(c.token, sizeof(c.token));
            send_packet(&c, A_AUTH, AUTH_TOKEN, 0, c.token, sizeof(c.token));
        } else if (h.command == A_AUTH) {
            if (h.arg0 == AUTH_SIGNATURE) {
                if (check_known_keys(c.token, payload, h.data_length)) {
                    c.authed = 1;
                    send_banner(&c);
                } else {
                    RAND_bytes(c.token, sizeof(c.token));
                    send_packet(&c, A_AUTH, AUTH_TOKEN, 0, c.token, sizeof(c.token));
                }
            } else if (h.arg0 == AUTH_RSAPUBLICKEY) {
                if (handle_pubkey((const char *) payload, h.data_length)) {
                    c.authed = 1;
                    send_banner(&c);
                } else {
                    break;
                }
            }
        } else if (c.authed && h.command == A_OPEN) {
            handle_open(&c, h.arg0, (const char *) payload);
        } else if (c.authed && h.command == A_WRTE) {
            Stream *s = find_stream(&c, h.arg1);
            if (s && s->pipe_in >= 0) {
                if (s->v2) {
                    size_t off = 0;
                    while (off + 5 <= h.data_length) {
                        unsigned char id = payload[off];
                        uint32_t plen = 0;
                        memcpy(&plen, payload + off + 1, 4);
                        off += 5;
                        if (off + plen > h.data_length)
                            break;
                        if (id == SHELL_STDIN && plen > 0) {
                            if (memchr(payload + off, 0x03, plen) && s->child_pid > 0)
                                kill(-s->child_pid, SIGINT);
                            (void) write(s->pipe_in, payload + off, plen);
                        } else if (id == SHELL_CLOSE_STDIN) {
                            close(s->pipe_in);
                            s->pipe_in = -1;
                        }
                        off += plen;
                    }
                } else if (s->is_sync) {
                    write_exact(s->pipe_in, payload, h.data_length);
                } else {
                    if (memchr(payload, 0x03, h.data_length) && s->child_pid > 0)
                        kill(-s->child_pid, SIGINT);
                    (void) write(s->pipe_in, payload, h.data_length);
                }
                send_packet(&c, A_OKAY, s->local_id, s->remote_id, NULL, 0);
            }
        } else if (c.authed && h.command == A_CLSE) {
            Stream *s = find_stream(&c, h.arg1);
            if (s)
                close_stream(&c, s);
        }
    }
    {
        Stream *s = c.streams;
        while (s) {
            Stream *next = s->next;
            close_stream(&c, s);
            s = next;
        }
    }
    free(payload);
    close(sock);
    return NULL;
}

int main(void)
{
    int port = 5555;
    const char *env_port = getenv("ADBD_PORT");
    signal(SIGPIPE, SIG_IGN);
    init_paths();
    if (env_port && atoi(env_port) > 0 && atoi(env_port) < 65536)
        port = atoi(env_port);
    for (;;) {
        if (adb_is_disabled()) {
            if (listen_sock >= 0) {
                close(listen_sock);
                listen_sock = -1;
            }
            usleep(500000);
            continue;
        }
        if (listen_sock < 0) {
            struct sockaddr_in addr;
            int one = 1;
            listen_sock = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (listen_sock < 0) {
                usleep(500000);
                continue;
            }
            setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
            memset(&addr, 0, sizeof(addr));
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons((uint16_t) port);
            if (bind(listen_sock, (struct sockaddr *) &addr, sizeof(addr)) != 0 || listen(listen_sock, 16) != 0) {
                close(listen_sock);
                listen_sock = -1;
                usleep(500000);
                continue;
            }
        }
        {
            struct pollfd pfd = { listen_sock, POLLIN, 0 };
            if (poll(&pfd, 1, 500) > 0) {
                int cli = accept4(listen_sock, NULL, NULL, SOCK_CLOEXEC);
                pthread_t th;
                if (cli >= 0) {
                    if (pthread_create(&th, NULL, client_thread, (void *) (intptr_t) cli) == 0)
                        pthread_detach(th);
                    else
                        close(cli);
                }
            }
        }
    }
    return 0;
}
