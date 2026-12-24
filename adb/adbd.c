#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "paths.h"
#include "keys.h"

#define ID_CNXN 0x4e584e43u
#define ID_AUTH 0x48545541u
#define ID_OPEN 0x4e45504fu
#define ID_OKAY 0x59414b4fu
#define ID_CLSE 0x45534c43u
#define ID_WRTE 0x45545257u
#define ADB_VERSION 0x01000001u
#define ADB_PAYLOAD 65536u
#define TOKEN_SIZE 20
#define HISTORY_LIMIT (200 * 1024)

int _dowildcard = 0;

typedef struct {
    uint32_t command;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t length;
    uint32_t check;
    uint32_t magic;
} Header;

typedef struct Chunk {
    struct Chunk *next;
    size_t size;
    size_t pos;
    unsigned char data[1];
} Chunk;

typedef struct Conn Conn;

typedef struct Stream {
    struct Stream *next;
    Conn *conn;
    uint32_t local;
    uint32_t remote;
    char *service;
    HANDLE ready;
    HANDLE closed;
    HANDLE finished;
    HANDLE arrived;
    CRITICAL_SECTION write_lock;
    Chunk *head;
    Chunk *tail;
    HANDLE job;
    HANDLE child_in;
    int v2;
    int pty;
    int has_command;
} Stream;

struct Conn {
    SOCKET socket;
    CRITICAL_SECTION send_lock;
    CRITICAL_SECTION lock;
    Stream *streams;
    uint32_t max_payload;
    uint32_t next_id;
    volatile LONG active;
    int trusted;
    unsigned char token[TOKEN_SIZE];
    unsigned char key[KEY_BLOB];
    Conn *older;
};

static CRITICAL_SECTION spawn_lock;
static CRITICAL_SECTION ask_lock;
static char denied[16][64];
static int denied_count;
static CRITICAL_SECTION history_lock;
static CRITICAL_SECTION list_lock;
static Conn *connections;

static void history(const char *format, ...)
{
    char path[PATH_LEN], old[PATH_LEN], text[400];
    WIN32_FILE_ATTRIBUTE_DATA info;
    SYSTEMTIME now;
    va_list arguments;
    FILE *f;
    char *p;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    for (p = text; *p; p++) {
        if ((unsigned char) *p < 32)
            *p = ' ';
    }
    GetLocalTime(&now);
    EnterCriticalSection(&history_lock);
    snprintf(path, sizeof(path), "%s\\data\\misc", image_root);
    CreateDirectoryA(path, NULL);
    snprintf(path, sizeof(path), "%s\\data\\misc\\adb", image_root);
    CreateDirectoryA(path, NULL);
    snprintf(path, sizeof(path), "%s\\data\\misc\\adb\\history.log", image_root);
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &info) && info.nFileSizeLow > HISTORY_LIMIT) {
        snprintf(old, sizeof(old), "%s\\data\\misc\\adb\\history.old", image_root);
        MoveFileExA(path, old, MOVEFILE_REPLACE_EXISTING);
    }
    f = fopen(path, "ab");
    if (f) {
        fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d\t%s\n", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                now.wSecond, text);
        fclose(f);
    }
    LeaveCriticalSection(&history_lock);
}

static int receive_all(SOCKET s, void *data, size_t size)
{
    char *p = (char *) data;
    while (size) {
        int got = recv(s, p, (int) size, 0);
        if (got <= 0)
            return 0;
        p += got;
        size -= (size_t) got;
    }
    return 1;
}

static int send_all(SOCKET s, const void *data, size_t size)
{
    const char *p = (const char *) data;
    while (size) {
        int done = send(s, p, (int) size, 0);
        if (done <= 0)
            return 0;
        p += done;
        size -= (size_t) done;
    }
    return 1;
}

static int send_message(Conn *conn, uint32_t command, uint32_t arg0, uint32_t arg1, const void *data, size_t size)
{
    const unsigned char *bytes = (const unsigned char *) data;
    Header header;
    size_t i;
    int ok;
    header.command = command;
    header.arg0 = arg0;
    header.arg1 = arg1;
    header.length = (uint32_t) size;
    header.check = 0;
    for (i = 0; i < size; i++)
        header.check += bytes[i];
    header.magic = command ^ 0xffffffffu;
    EnterCriticalSection(&conn->send_lock);
    ok = send_all(conn->socket, &header, sizeof(header)) && (!size || send_all(conn->socket, data, size));
    LeaveCriticalSection(&conn->send_lock);
    return ok;
}

static int stream_write(Stream *s, const void *data, size_t size)
{
    const unsigned char *p = (const unsigned char *) data;
    int ok = 1;
    EnterCriticalSection(&s->write_lock);
    while (size && ok) {
        HANDLE wait[2];
        size_t part = size < s->conn->max_payload ? size : s->conn->max_payload;
        wait[0] = s->closed;
        wait[1] = s->ready;
        ok = WaitForMultipleObjects(2, wait, FALSE, INFINITE) == WAIT_OBJECT_0 + 1
             && send_message(s->conn, ID_WRTE, s->local, s->remote, p, part);
        p += part;
        size -= part;
    }
    LeaveCriticalSection(&s->write_lock);
    return ok;
}

static size_t stream_read(Stream *s, void *data, size_t size)
{
    for (;;) {
        Chunk *chunk;
        size_t part = 0;
        int consumed = 0;
        HANDLE wait[3];
        EnterCriticalSection(&s->conn->lock);
        chunk = s->head;
        if (chunk) {
            part = chunk->size - chunk->pos < size ? chunk->size - chunk->pos : size;
            memcpy(data, chunk->data + chunk->pos, part);
            chunk->pos += part;
            if (chunk->pos == chunk->size) {
                s->head = chunk->next;
                if (!s->head)
                    s->tail = NULL;
                free(chunk);
                consumed = 1;
            }
        }
        LeaveCriticalSection(&s->conn->lock);
        if (part) {
            if (consumed)
                send_message(s->conn, ID_OKAY, s->local, s->remote, NULL, 0);
            return part;
        }
        wait[0] = s->arrived;
        wait[1] = s->closed;
        wait[2] = s->finished;
        if (WaitForMultipleObjects(3, wait, FALSE, INFINITE) != WAIT_OBJECT_0)
            return 0;
    }
}

static int stream_exact(Stream *s, void *data, size_t size)
{
    unsigned char *p = (unsigned char *) data;
    while (size) {
        size_t got = stream_read(s, p, size);
        if (!got)
            return 0;
        p += got;
        size -= got;
    }
    return 1;
}

static void put32(unsigned char *p, uint32_t value)
{
    memcpy(p, &value, 4);
}

typedef struct {
    Stream *stream;
    size_t used;
    unsigned char data[32768];
} Output;

static int flush_output(Output *o)
{
    int ok = !o->used || stream_write(o->stream, o->data, o->used);
    o->used = 0;
    return ok;
}

static int append_output(Output *o, const void *data, size_t size)
{
    const unsigned char *p = (const unsigned char *) data;
    while (size) {
        size_t room = sizeof(o->data) - o->used;
        size_t part = size < room ? size : room;
        memcpy(o->data + o->used, p, part);
        o->used += part;
        p += part;
        size -= part;
        if (o->used == sizeof(o->data) && !flush_output(o))
            return 0;
    }
    return 1;
}

static uint32_t unix_time(const FILETIME *stamp)
{
    uint64_t value = ((uint64_t) stamp->dwHighDateTime << 32) | stamp->dwLowDateTime;
    return value < 116444736000000000ULL ? 0 : (uint32_t) ((value - 116444736000000000ULL) / 10000000ULL);
}

static uint32_t file_mode(DWORD attributes)
{
    return attributes & FILE_ATTRIBUTE_DIRECTORY ? 040771u : 0100664u;
}

static int sync_fail(Stream *s, const char *reason)
{
    unsigned char message[256];
    size_t size = strlen(reason);
    if (size > sizeof(message) - 8)
        size = sizeof(message) - 8;
    memcpy(message, "FAIL", 4);
    put32(message + 4, (uint32_t) size);
    memcpy(message + 8, reason, size);
    return stream_write(s, message, size + 8);
}

static void make_parents(char *host)
{
    char *p;
    for (p = host + strlen(image_root) + 1; *p; p++) {
        if (*p == '\\') {
            *p = 0;
            CreateDirectoryA(host, NULL);
            *p = '\\';
        }
    }
}

static int sync_stat(Stream *s, const char *path)
{
    char android[PATH_LEN], host[PATH_LEN];
    WIN32_FILE_ATTRIBUTE_DATA info;
    unsigned char reply[16];
    memset(reply, 0, sizeof(reply));
    memcpy(reply, "STAT", 4);
    if (normalize_path("/", path, android)) {
        host_path(android, host, sizeof(host));
        if (GetFileAttributesExA(host, GetFileExInfoStandard, &info)) {
            put32(reply + 4, file_mode(info.dwFileAttributes));
            put32(reply + 8, info.nFileSizeLow);
            put32(reply + 12, unix_time(&info.ftLastWriteTime));
        }
    }
    return stream_write(s, reply, sizeof(reply));
}

static int sync_list(Stream *s, const char *path)
{
    char android[PATH_LEN], host[PATH_LEN], pattern[PATH_LEN + 4], entry[PATH_LEN];
    Output *output = (Output *) calloc(1, sizeof(Output));
    unsigned char record[20];
    WIN32_FIND_DATAA info;
    HANDLE find;
    int ok = 1;
    if (!output)
        return 0;
    output->stream = s;
    if (normalize_path("/", path, android)) {
        host_path(android, host, sizeof(host));
        snprintf(pattern, sizeof(pattern), "%s\\*", host);
        find = FindFirstFileA(pattern, &info);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                uint32_t size = (uint32_t) strlen(info.cFileName);
                if (!strcmp(info.cFileName, ".") || !strcmp(info.cFileName, ".."))
                    continue;
                snprintf(entry, sizeof(entry), "/%s", info.cFileName);
                if (!strcmp(android, "/") && !top_folder(entry))
                    continue;
                memcpy(record, "DENT", 4);
                put32(record + 4, file_mode(info.dwFileAttributes));
                put32(record + 8, info.nFileSizeLow);
                put32(record + 12, unix_time(&info.ftLastWriteTime));
                put32(record + 16, size);
                ok = append_output(output, record, sizeof(record)) && append_output(output, info.cFileName, size);
            } while (ok && FindNextFileA(find, &info));
            FindClose(find);
        }
    }
    memset(record, 0, sizeof(record));
    memcpy(record, "DONE", 4);
    ok = ok && append_output(output, record, sizeof(record)) && flush_output(output);
    free(output);
    return ok;
}

static int sync_receive(Stream *s, const char *path)
{
    char android[PATH_LEN], host[PATH_LEN];
    unsigned char *buffer = (unsigned char *) malloc(8 + 32768);
    HANDLE file = INVALID_HANDLE_VALUE;
    DWORD got;
    int ok = 1;
    if (normalize_path("/", path, android)) {
        host_path(android, host, sizeof(host));
        file = CreateFileA(host, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (!buffer || file == INVALID_HANDLE_VALUE) {
        free(buffer);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        return sync_fail(s, "No such file or directory");
    }
    while (ok && ReadFile(file, buffer + 8, 32768, &got, NULL) && got) {
        memcpy(buffer, "DATA", 4);
        put32(buffer + 4, got);
        ok = stream_write(s, buffer, got + 8);
    }
    CloseHandle(file);
    memcpy(buffer, "DONE", 4);
    put32(buffer + 4, 0);
    ok = ok && stream_write(s, buffer, 8);
    free(buffer);
    return ok;
}

static int sync_send(Stream *s, char *spec)
{
    char android[PATH_LEN], host[PATH_LEN], temporary[PATH_LEN + 16];
    char *comma = strrchr(spec, ',');
    unsigned char *buffer = (unsigned char *) malloc(ADB_PAYLOAD);
    HANDLE file = INVALID_HANDLE_VALUE;
    const char *problem = NULL;
    uint32_t stamp = 0;
    if (!buffer)
        return 0;
    if (comma)
        *comma = 0;
    if (!normalize_path("/", spec, android)) {
        problem = "No such file or directory";
    } else if (!writable_path(android)) {
        problem = "Read-only file system";
    } else {
        host_path(android, host, sizeof(host));
        snprintf(temporary, sizeof(temporary), "%s.adbpart", host);
        make_parents(host);
        file = CreateFileA(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE)
            problem = "cannot create file";
    }
    for (;;) {
        unsigned char head[8];
        uint32_t size;
        DWORD done;
        if (!stream_exact(s, head, 8))
            break;
        memcpy(&size, head + 4, 4);
        if (!memcmp(head, "DONE", 4)) {
            stamp = size;
            break;
        }
        if (memcmp(head, "DATA", 4) || size > ADB_PAYLOAD || !stream_exact(s, buffer, size)) {
            problem = "protocol error";
            break;
        }
        if (!problem && (!WriteFile(file, buffer, size, &done, NULL) || done != size))
            problem = "No space left on device";
    }
    free(buffer);
    if (file != INVALID_HANDLE_VALUE) {
        if (!problem && stamp) {
            uint64_t value = (uint64_t) stamp * 10000000ULL + 116444736000000000ULL;
            FILETIME time;
            time.dwLowDateTime = (DWORD) value;
            time.dwHighDateTime = (DWORD) (value >> 32);
            SetFileTime(file, NULL, NULL, &time);
        }
        CloseHandle(file);
        if (!problem && !MoveFileExA(temporary, host, MOVEFILE_REPLACE_EXISTING))
            problem = "cannot replace file";
        if (problem || !stamp) {
            DeleteFileA(temporary);
            if (!problem)
                return 0;
        }
    }
    if (problem)
        return sync_fail(s, problem);
    return stream_write(s, "OKAY\0\0\0\0", 8);
}

static void serve_sync(Stream *s)
{
    for (;;) {
        unsigned char head[8];
        char path[PATH_LEN + 16];
        uint32_t size;
        int ok;
        if (!stream_exact(s, head, 8))
            return;
        memcpy(&size, head + 4, 4);
        if (size >= sizeof(path) || !stream_exact(s, path, size))
            return;
        path[size] = 0;
        if (!memcmp(head, "RECV", 4))
            history("Pull %s", path);
        else if (!memcmp(head, "SEND", 4))
            history("Push %.*s", (int) strcspn(path, ","), path);
        if (!memcmp(head, "STAT", 4))
            ok = sync_stat(s, path);
        else if (!memcmp(head, "LIST", 4))
            ok = sync_list(s, path);
        else if (!memcmp(head, "RECV", 4))
            ok = sync_receive(s, path);
        else if (!memcmp(head, "SEND", 4))
            ok = sync_send(s, path);
        else
            return;
        if (!ok)
            return;
    }
}

typedef struct {
    Stream *stream;
    HANDLE pipe;
    unsigned char id;
} Pump;

static DWORD WINAPI output_thread(LPVOID argument)
{
    Pump *pump = (Pump *) argument;
    Stream *s = pump->stream;
    unsigned char raw[8192];
    unsigned char packet[5 + 16384];
    DWORD got, i;
    while (ReadFile(pump->pipe, raw, sizeof(raw), &got, NULL) && got) {
        size_t size = 0;
        for (i = 0; i < got; i++) {
            if (s->pty && raw[i] == '\n')
                packet[5 + size++] = '\r';
            packet[5 + size++] = raw[i];
        }
        packet[0] = pump->id;
        put32(packet + 1, (uint32_t) size);
        if (s->v2 ? !stream_write(s, packet, size + 5) : !stream_write(s, packet + 5, size))
            break;
    }
    return 0;
}

static void close_child_input(Stream *s)
{
    if (s->child_in) {
        CloseHandle(s->child_in);
        s->child_in = NULL;
    }
}

static int feed_child(Stream *s, const unsigned char *data, size_t size)
{
    DWORD done;
    if (s->pty && s->has_command && memchr(data, 3, size)) {
        TerminateJobObject(s->job, 130);
        return 0;
    }
    while (size && s->child_in) {
        if (!WriteFile(s->child_in, data, (DWORD) size, &done, NULL) || !done) {
            close_child_input(s);
            break;
        }
        data += done;
        size -= done;
    }
    return 1;
}

static DWORD WINAPI input_thread(LPVOID argument)
{
    Stream *s = (Stream *) argument;
    unsigned char buffer[8192];
    if (!s->v2) {
        size_t got;
        while ((got = stream_read(s, buffer, sizeof(buffer))) != 0 && feed_child(s, buffer, got))
            ;
    } else {
        unsigned char head[5];
        while (stream_exact(s, head, 5)) {
            uint32_t left;
            memcpy(&left, head + 1, 4);
            while (left) {
                size_t got = stream_read(s, buffer, left < sizeof(buffer) ? left : sizeof(buffer));
                if (!got)
                    goto done;
                left -= (uint32_t) got;
                if (head[0] == 0 && !feed_child(s, buffer, got))
                    goto done;
            }
            if (head[0] == 4)
                close_child_input(s);
        }
    }
done:
    close_child_input(s);
    return 0;
}

static void quote_argument(char *line, size_t size, const char *arg)
{
    size_t n = strlen(line);
    const char *p;
    if (n + 4 >= size)
        return;
    line[n++] = ' ';
    line[n++] = '"';
    for (p = arg;; p++) {
        size_t slashes = 0, i;
        while (*p == '\\') {
            p++;
            slashes++;
        }
        if (!*p || *p == '"')
            slashes = slashes * 2 + (*p == '"');
        for (i = 0; i < slashes && n + 3 < size; i++)
            line[n++] = '\\';
        if (!*p)
            break;
        if (n + 3 < size)
            line[n++] = *p;
    }
    line[n++] = '"';
    line[n] = 0;
}

static void serve_shell(Stream *s, const char *command)
{
    char program[PATH_LEN];
    size_t size = strlen(command) * 2 + PATH_LEN + 32;
    char *line;
    HANDLE in_read = NULL, out_write = NULL, out_read = NULL, err_read = NULL, err_write = NULL;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit;
    HANDLE threads[2], feeder, wait[2];
    Pump pumps[2];
    DWORD code = 1;
    int count = 0, lost;
    BOOL started;
    if (size > 32000)
        size = 32000;
    line = (char *) calloc(1, size);
    if (!line)
        return;
    snprintf(program, sizeof(program), "%s\\adbsh.exe", run_dir);
    snprintf(line, size, "\"%s\"", program);
    s->has_command = *command != 0;
    if (s->has_command) {
        snprintf(line + strlen(line), size - strlen(line), " -c");
        quote_argument(line, size, command);
    } else if (s->pty) {
        snprintf(line + strlen(line), size - strlen(line), " -i");
    }
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    EnterCriticalSection(&spawn_lock);
    CreatePipe(&in_read, &s->child_in, NULL, 1 << 16);
    CreatePipe(&out_read, &out_write, NULL, 1 << 16);
    if (s->v2)
        CreatePipe(&err_read, &err_write, NULL, 1 << 16);
    SetHandleInformation(in_read, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    SetHandleInformation(out_write, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    if (err_write)
        SetHandleInformation(err_write, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    startup.hStdInput = in_read;
    startup.hStdOutput = out_write;
    startup.hStdError = err_write ? err_write : out_write;
    started = CreateProcessA(program, line, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL,
                             &startup, &process);
    CloseHandle(in_read);
    CloseHandle(out_write);
    if (err_write)
        CloseHandle(err_write);
    LeaveCriticalSection(&spawn_lock);
    free(line);
    if (started) {
        s->job = CreateJobObjectA(NULL, NULL);
        memset(&limit, 0, sizeof(limit));
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(s->job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
        AssignProcessToJobObject(s->job, process.hProcess);
        ResumeThread(process.hThread);
        CloseHandle(process.hThread);
        pumps[0].stream = s;
        pumps[0].pipe = out_read;
        pumps[0].id = 1;
        threads[count++] = CreateThread(NULL, 0, output_thread, &pumps[0], 0, NULL);
        if (s->v2) {
            pumps[1].stream = s;
            pumps[1].pipe = err_read;
            pumps[1].id = 2;
            threads[count++] = CreateThread(NULL, 0, output_thread, &pumps[1], 0, NULL);
        }
        feeder = CreateThread(NULL, 0, input_thread, s, 0, NULL);
        wait[0] = process.hProcess;
        wait[1] = s->closed;
        lost = WaitForMultipleObjects(2, wait, FALSE, INFINITE) != WAIT_OBJECT_0;
        if (lost && WaitForSingleObject(process.hProcess, 1000) != WAIT_OBJECT_0)
            TerminateJobObject(s->job, 137);
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &code);
        if (WaitForMultipleObjects(count, threads, TRUE, 3000) == WAIT_TIMEOUT) {
            TerminateJobObject(s->job, 137);
            WaitForMultipleObjects(count, threads, TRUE, INFINITE);
        }
        if (s->v2 && WaitForSingleObject(s->closed, 0) != WAIT_OBJECT_0) {
            unsigned char packet[6] = { 3, 1, 0, 0, 0, 0 };
            packet[5] = (unsigned char) (code > 255 ? 255 : code);
            stream_write(s, packet, sizeof(packet));
        }
        SetEvent(s->finished);
        TerminateJobObject(s->job, 137);
        WaitForSingleObject(feeder, INFINITE);
        CloseHandle(feeder);
        CloseHandle(threads[0]);
        if (count > 1)
            CloseHandle(threads[1]);
        CloseHandle(process.hProcess);
        CloseHandle(s->job);
    }
    close_child_input(s);
    CloseHandle(out_read);
    if (err_read)
        CloseHandle(err_read);
}

static DWORD WINAPI stream_thread(LPVOID argument)
{
    Stream *s = (Stream *) argument;
    Conn *conn = s->conn;
    Stream **link;
    const char *colon = strchr(s->service, ':');
    if (!strncmp(s->service, "reboot:", 7)) {
        const char *reason = s->service + 7;
        history("Reboot requested %s", reason);
        power_request(!strcmp(reason, "-p") ? "shutdown" : !strcmp(reason, "recovery") ? "recovery" : "reboot");
    } else if (!strcmp(s->service, "sync:")) {
        serve_sync(s);
    } else if (!strncmp(s->service, "exec:", 5)) {
        history("Exec: %s", s->service + 5);
        serve_shell(s, s->service + 5);
    } else if (!strncmp(s->service, "shell", 5) && colon) {
        char options[128];
        snprintf(options, sizeof(options), "%.*s,", (int) (colon - s->service - 5), s->service + 5);
        s->v2 = strstr(options, ",v2,") != NULL;
        s->pty = strstr(options, ",pty,") != NULL || (!s->v2 && !colon[1]);
        if (colon[1])
            history("Shell: %s", colon + 1);
        else
            history("Interactive shell opened");
        serve_shell(s, colon + 1);
    } else if (!strncmp(s->service, "root:", 5)) {
        stream_write(s, "adbd is already running as root\n", 32);
    }
    WaitForSingleObject(s->ready, 3000);
    if (WaitForSingleObject(s->closed, 0) != WAIT_OBJECT_0)
        send_message(conn, ID_CLSE, s->local, s->remote, NULL, 0);
    EnterCriticalSection(&conn->lock);
    for (link = &conn->streams; *link; link = &(*link)->next) {
        if (*link == s) {
            *link = s->next;
            break;
        }
    }
    LeaveCriticalSection(&conn->lock);
    while (s->head) {
        Chunk *chunk = s->head;
        s->head = chunk->next;
        free(chunk);
    }
    CloseHandle(s->ready);
    CloseHandle(s->closed);
    CloseHandle(s->finished);
    CloseHandle(s->arrived);
    DeleteCriticalSection(&s->write_lock);
    free(s->service);
    free(s);
    InterlockedDecrement(&conn->active);
    return 0;
}

static int known_service(const char *name)
{
    return !strcmp(name, "sync:") || !strncmp(name, "exec:", 5) || !strncmp(name, "root:", 5) || !strncmp(name, "reboot:", 7)
           || (!strncmp(name, "shell", 5) && strchr(name, ':'));
}

static void open_stream(Conn *conn, uint32_t remote, const char *name)
{
    Stream *s;
    HANDLE thread;
    if (!known_service(name) || conn->active >= 64 || !(s = (Stream *) calloc(1, sizeof(Stream)))) {
        send_message(conn, ID_CLSE, 0, remote, NULL, 0);
        return;
    }
    s->conn = conn;
    s->local = ++conn->next_id;
    s->remote = remote;
    s->service = _strdup(name);
    s->ready = CreateEventA(NULL, FALSE, TRUE, NULL);
    s->closed = CreateEventA(NULL, TRUE, FALSE, NULL);
    s->finished = CreateEventA(NULL, TRUE, FALSE, NULL);
    s->arrived = CreateEventA(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&s->write_lock);
    EnterCriticalSection(&conn->lock);
    s->next = conn->streams;
    conn->streams = s;
    LeaveCriticalSection(&conn->lock);
    InterlockedIncrement(&conn->active);
    send_message(conn, ID_OKAY, s->local, remote, NULL, 0);
    thread = CreateThread(NULL, 0, stream_thread, s, 0, NULL);
    if (thread)
        CloseHandle(thread);
}

static int verify_signature(const unsigned char *blob, const unsigned char *token, unsigned char *signature, size_t size)
{
    struct {
        BCRYPT_RSAKEY_BLOB head;
        unsigned char exponent[3];
        unsigned char modulus[256];
    } key;
    BCRYPT_PKCS1_PADDING_INFO padding = { BCRYPT_SHA1_ALGORITHM };
    BCRYPT_ALG_HANDLE algorithm;
    BCRYPT_KEY_HANDLE handle;
    uint32_t exponent;
    int i, ok = 0;
    memset(&key, 0, sizeof(key));
    key.head.Magic = BCRYPT_RSAPUBLIC_MAGIC;
    key.head.BitLength = 2048;
    key.head.cbPublicExp = 3;
    key.head.cbModulus = 256;
    memcpy(&exponent, blob + KEY_BLOB - 4, 4);
    key.exponent[0] = (unsigned char) (exponent >> 16);
    key.exponent[1] = (unsigned char) (exponent >> 8);
    key.exponent[2] = (unsigned char) exponent;
    for (i = 0; i < 256; i++)
        key.modulus[i] = blob[8 + 255 - i];
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_RSA_ALGORITHM, NULL, 0))
        return 0;
    if (!BCryptImportKeyPair(algorithm, NULL, BCRYPT_RSAPUBLIC_BLOB, &handle, (PUCHAR) &key,
                             sizeof(key.head) + sizeof(key.exponent) + sizeof(key.modulus), 0)) {
        ok = !BCryptVerifySignature(handle, &padding, (PUCHAR) token, TOKEN_SIZE, signature, (ULONG) size,
                                    BCRYPT_PAD_PKCS1);
        BCryptDestroyKey(handle);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok;
}

static void key_file(char *path, size_t size)
{
    snprintf(path, size, "%s\\data\\misc\\adb\\adb_keys", image_root);
}

static int signed_by_known_key(const unsigned char *token, unsigned char *signature, size_t size, unsigned char *key)
{
    char path[PATH_LEN], line[2048];
    unsigned char blob[KEY_BLOB];
    int found = 0;
    FILE *f;
    key_file(path, sizeof(path));
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (!found && fgets(line, sizeof(line), f))
        found = decode_key(line, blob) && verify_signature(blob, token, signature, size);
    fclose(f);
    if (found)
        memcpy(key, blob, KEY_BLOB);
    return found;
}

static int ask_user(const char *public_key)
{
    unsigned char blob[KEY_BLOB];
    char print[64], path[PATH_LEN], folder[PATH_LEN], message[512];
    const char *owner;
    FILE *f;
    int i, allowed = 0;
    if (strpbrk(public_key, "\r\n") || !decode_key(public_key, blob) || !fingerprint(blob, print, sizeof(print)))
        return 0;
    owner = strchr(public_key, ' ');
    EnterCriticalSection(&ask_lock);
    key_file(path, sizeof(path));
    f = fopen(path, "rb");
    if (f) {
        char line[2048];
        while (!allowed && fgets(line, sizeof(line), f)) {
            unsigned char stored[KEY_BLOB];
            allowed = decode_key(line, stored) && !memcmp(stored, blob, KEY_BLOB);
        }
        fclose(f);
    }
    for (i = 0; !allowed && i < denied_count; i++) {
        if (!strcmp(denied[i], print)) {
            history("Refused %s", print);
            LeaveCriticalSection(&ask_lock);
            return 0;
        }
    }
    if (!allowed) {
        snprintf(message, sizeof(message),
                 "Allow debugging from this computer?\n\nA program wants to control Android with adb. It will be able to "
                 "install apps and read or change files.\n\nRSA key fingerprint:\n%s\n%.100s",
                 print, owner ? owner + 1 : "");
        allowed = MessageBoxA(NULL, message, "Android - USB debugging",
                              MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND) == IDYES;
        if (allowed) {
            snprintf(folder, sizeof(folder), "%s\\data\\misc", image_root);
            CreateDirectoryA(folder, NULL);
            snprintf(folder, sizeof(folder), "%s\\data\\misc\\adb", image_root);
            CreateDirectoryA(folder, NULL);
            f = fopen(path, "ab");
            if (f) {
                fprintf(f, "%s\n", public_key);
                fclose(f);
            }
        } else if (denied_count < 16) {
            history("Denied %s", print);
            strcpy(denied[denied_count++], print);
        }
    }
    LeaveCriticalSection(&ask_lock);
    return allowed;
}

static void read_model(char *model, size_t size)
{
    char path[PATH_LEN], line[256];
    FILE *f;
    size_t i;
    snprintf(model, size, "AndroidPort");
    snprintf(path, sizeof(path), "%s\\data\\hardware.prop", image_root);
    f = fopen(path, "rb");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "ro.product.model=", 17))
            snprintf(model, size, "%s", line + 17);
    }
    fclose(f);
    for (i = 0; model[i]; i++) {
        if (model[i] == ';' || model[i] == '=')
            model[i] = '_';
    }
}

static void trust(Conn *conn)
{
    char model[128], banner[320];
    conn->trusted = 1;
    read_model(model, sizeof(model));
    snprintf(banner, sizeof(banner),
             "device::ro.product.name=sdk_x86;ro.product.model=%s;ro.product.device=generic_x86;features=shell_v2", model);
    send_message(conn, ID_CNXN, ADB_VERSION, ADB_PAYLOAD, banner, strlen(banner));
}

static void challenge(Conn *conn)
{
    if (!BCryptGenRandom(NULL, conn->token, TOKEN_SIZE, BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        send_message(conn, ID_AUTH, 1, 0, conn->token, TOKEN_SIZE);
}

static void handle_stream_message(Conn *conn, const Header *header, unsigned char *data)
{
    Stream *s;
    EnterCriticalSection(&conn->lock);
    for (s = conn->streams; s && !(s->local == header->arg1 && (!header->arg0 || s->remote == header->arg0)); s = s->next)
        ;
    if (s) {
        if (header->command == ID_OKAY) {
            SetEvent(s->ready);
        } else if (header->command == ID_CLSE) {
            SetEvent(s->closed);
        } else if (header->length) {
            Chunk *chunk = (Chunk *) malloc(sizeof(Chunk) + header->length);
            if (chunk) {
                chunk->next = NULL;
                chunk->size = header->length;
                chunk->pos = 0;
                memcpy(chunk->data, data, header->length);
                if (s->tail)
                    s->tail->next = chunk;
                else
                    s->head = chunk;
                s->tail = chunk;
                SetEvent(s->arrived);
            }
        }
    }
    LeaveCriticalSection(&conn->lock);
}

static void forget_connection(Conn *conn)
{
    Conn **link;
    EnterCriticalSection(&list_lock);
    for (link = &connections; *link; link = &(*link)->older) {
        if (*link == conn) {
            *link = conn->older;
            break;
        }
    }
    LeaveCriticalSection(&list_lock);
}

static int key_is_saved(const unsigned char *key)
{
    char path[PATH_LEN], line[2048];
    unsigned char stored[KEY_BLOB];
    int found = 0;
    FILE *f;
    key_file(path, sizeof(path));
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (!found && fgets(line, sizeof(line), f))
        found = decode_key(line, stored) && !memcmp(stored, key, KEY_BLOB);
    fclose(f);
    return found;
}

static void drop_connections(int only_revoked)
{
    Conn *conn;
    EnterCriticalSection(&list_lock);
    for (conn = connections; conn; conn = conn->older) {
        if (!only_revoked || (conn->trusted && !key_is_saved(conn->key)))
            shutdown(conn->socket, SD_BOTH);
    }
    LeaveCriticalSection(&list_lock);
}

static SOCKET open_listener(int port)
{
    struct sockaddr_in address;
    BOOL exclusive = TRUE;
    SOCKET listener = WSASocketA(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (listener == INVALID_SOCKET)
        return INVALID_SOCKET;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *) &exclusive, sizeof(exclusive));
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((u_short) port);
    if (bind(listener, (struct sockaddr *) &address, sizeof(address)) || listen(listener, 8)) {
        closesocket(listener);
        return INVALID_SOCKET;
    }
    return listener;
}

static DWORD WINAPI connection_thread(LPVOID argument)
{
    Conn *conn = (Conn *) argument;
    unsigned char *data = (unsigned char *) malloc(ADB_PAYLOAD + 1);
    Header header;
    Stream *s;
    while (data && receive_all(conn->socket, &header, sizeof(header))) {
        if (header.magic != (header.command ^ 0xffffffffu) || header.length > ADB_PAYLOAD
            || !receive_all(conn->socket, data, header.length))
            break;
        data[header.length] = 0;
        if (header.command == ID_CNXN) {
            if (conn->trusted)
                break;
            conn->max_payload = header.arg1 < ADB_PAYLOAD ? header.arg1 : ADB_PAYLOAD;
            if (conn->max_payload < 4096)
                conn->max_payload = 4096;
            challenge(conn);
        } else if (header.command == ID_AUTH && !conn->trusted) {
            if (header.arg0 == 2) {
                if (signed_by_known_key(conn->token, data, header.length, conn->key)) {
                    trust(conn);
                    history("Connected (saved key)");
                } else
                    challenge(conn);
            } else if (header.arg0 == 3 && header.length < 2000 && ask_user((const char *) data)) {
                decode_key((const char *) data, conn->key);
                trust(conn);
                history("Connected (allowed by you)");
            }
        } else if (!conn->trusted) {
            continue;
        } else if (header.command == ID_OPEN) {
            open_stream(conn, header.arg0, (const char *) data);
        } else if (header.command == ID_OKAY || header.command == ID_WRTE || header.command == ID_CLSE) {
            handle_stream_message(conn, &header, data);
        }
    }
    free(data);
    if (conn->trusted)
        history("Disconnected");
    forget_connection(conn);
    EnterCriticalSection(&conn->lock);
    for (s = conn->streams; s; s = s->next)
        SetEvent(s->closed);
    LeaveCriticalSection(&conn->lock);
    shutdown(conn->socket, SD_BOTH);
    while (conn->active)
        Sleep(20);
    closesocket(conn->socket);
    DeleteCriticalSection(&conn->send_lock);
    DeleteCriticalSection(&conn->lock);
    free(conn);
    return 0;
}

int main(void)
{
    char path[PATH_LEN], value[16];
    WSADATA winsock;
    SOCKET listener = INVALID_SOCKET;
    int port = 5555;
    init_paths();
    snprintf(path, sizeof(path), "%s\\data\\misc\\adb\\disabled", image_root);
    if (GetEnvironmentVariableA("ADBD_PORT", value, sizeof(value)))
        port = atoi(value);
    InitializeCriticalSection(&spawn_lock);
    InitializeCriticalSection(&ask_lock);
    InitializeCriticalSection(&history_lock);
    InitializeCriticalSection(&list_lock);
    if (WSAStartup(MAKEWORD(2, 2), &winsock))
        return 1;
    for (;;) {
        struct timeval wait = { 0, 500000 };
        fd_set ready;
        SOCKET client;
        Conn *conn;
        HANDLE thread;
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
            if (listener != INVALID_SOCKET) {
                closesocket(listener);
                listener = INVALID_SOCKET;
                history("ADB turned off");
            }
            drop_connections(0);
            EnterCriticalSection(&ask_lock);
            denied_count = 0;
            LeaveCriticalSection(&ask_lock);
            Sleep(500);
            continue;
        }
        if (listener == INVALID_SOCKET) {
            listener = open_listener(port);
            if (listener == INVALID_SOCKET) {
                Sleep(2000);
                continue;
            }
        }
        drop_connections(1);
        FD_ZERO(&ready);
        FD_SET(listener, &ready);
        if (select(0, &ready, NULL, NULL, &wait) <= 0)
            continue;
        client = accept(listener, NULL, NULL);
        if (client == INVALID_SOCKET) {
            Sleep(100);
            continue;
        }
        SetHandleInformation((HANDLE) client, HANDLE_FLAG_INHERIT, 0);
        conn = (Conn *) calloc(1, sizeof(Conn));
        if (!conn) {
            closesocket(client);
            continue;
        }
        conn->socket = client;
        conn->max_payload = 4096;
        InitializeCriticalSection(&conn->send_lock);
        InitializeCriticalSection(&conn->lock);
        EnterCriticalSection(&list_lock);
        conn->older = connections;
        connections = conn;
        LeaveCriticalSection(&list_lock);
        thread = CreateThread(NULL, 0, connection_thread, conn, 0, NULL);
        if (thread) {
            CloseHandle(thread);
        } else {
            forget_connection(conn);
            closesocket(client);
        }
    }
}
