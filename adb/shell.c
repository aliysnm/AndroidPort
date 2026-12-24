#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "paths.h"

#define LINE_LEN 4096
#define TOKEN_MAX 512
#define WORD_MAX 256
#define STAGE_MAX 16
#define CHILD_MAX 64
#define HISTORY_MAX 32
#define LOG_MAX 32
#define RULE_MAX 32
#define PROP_MAX 1024

enum { OP_WORD, OP_SEQ, OP_AND, OP_OR, OP_PIPE, OP_OUT, OP_APPEND, OP_IN, OP_ERR, OP_ERR_APPEND, OP_ERR_OUT };

typedef struct {
    int op;
    char *text;
} Token;

typedef struct {
    HANDLE in;
    HANDLE out;
    HANDLE err;
    int argc;
    char *argv[WORD_MAX + 1];
    HANDLE opened[8];
    int opened_count;
    HANDLE pipe_in;
    HANDLE pipe_out;
    int status;
} Call;

typedef struct {
    HANDLE handle;
    char buf[8192];
    DWORD size;
    DWORD pos;
} Source;

int _dowildcard = 0;
static char cwd[PATH_LEN] = "/";
static int last_status;
static int leaving = -1;
static int tty;
static volatile LONG interrupted;
static volatile LONG running;
static CRITICAL_SECTION spawn_lock;
static HANDLE children[CHILD_MAX];
static HANDLE nul_handle;
static HANDLE default_in;

static void run_line(const char *line, HANDLE in, HANDLE out, HANDLE err);
static int run_call(Call *c);

static int put(HANDLE h, const char *data, size_t size)
{
    DWORD done;
    while (size) {
        if (!WriteFile(h, data, (DWORD) size, &done, NULL) || !done)
            return 0;
        data += done;
        size -= done;
    }
    return 1;
}

static int say(HANDLE h, const char *format, ...)
{
    char text[LINE_LEN + PATH_LEN];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return put(h, text, strlen(text));
}

static int next_line(Source *s, char *line, size_t size)
{
    size_t used = 0;
    for (;;) {
        if (s->pos == s->size) {
            s->pos = 0;
            if (!ReadFile(s->handle, s->buf, sizeof(s->buf), &s->size, NULL) || !s->size) {
                s->size = 0;
                if (!used)
                    return 0;
                break;
            }
        }
        if (s->buf[s->pos] == '\n') {
            s->pos++;
            break;
        }
        if (used + 1 < size)
            line[used++] = s->buf[s->pos];
        s->pos++;
    }
    if (used && line[used - 1] == '\r')
        used--;
    line[used] = 0;
    return 1;
}

static int resolve(Call *c, const char *name, char *android, char *host)
{
    if (!normalize_path(cwd, name, android)) {
        say(c->err, "%s: %s: No such file or directory\n", c->argv[0], name);
        return 0;
    }
    host_path(android, host, PATH_LEN);
    return 1;
}

static int resolve_writable(Call *c, const char *name, char *android, char *host)
{
    if (!resolve(c, name, android, host))
        return 0;
    if (!writable_path(android)) {
        say(c->err, "%s: %s: Read-only file system\n", c->argv[0], name);
        return 0;
    }
    return 1;
}

static HANDLE open_android(const char *name, int writing, int append, HANDLE err)
{
    char android[PATH_LEN], host[PATH_LEN];
    HANDLE h;
    if (!normalize_path(cwd, name, android)) {
        say(err, "sh: %s: No such file or directory\n", name);
        return INVALID_HANDLE_VALUE;
    }
    if (!strcmp(android, "/dev/null")) {
        snprintf(host, sizeof(host), "NUL");
    } else {
        if (writing && !writable_path(android)) {
            say(err, "sh: %s: Read-only file system\n", name);
            return INVALID_HANDLE_VALUE;
        }
        host_path(android, host, sizeof(host));
    }
    h = CreateFileA(host, writing ? (append ? FILE_APPEND_DATA : GENERIC_WRITE) : GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    writing ? (append ? OPEN_ALWAYS : CREATE_ALWAYS) : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        say(err, "sh: %s: %s\n", name, writing ? "cannot open for writing" : "No such file or directory");
    return h;
}

static int copy_stream(HANDLE from, HANDLE to)
{
    char buf[32768];
    DWORD got;
    while (!interrupted && ReadFile(from, buf, sizeof(buf), &got, NULL) && got) {
        if (!put(to, buf, got))
            return 0;
    }
    return 1;
}

static void track(HANDLE process, int add)
{
    int i;
    EnterCriticalSection(&spawn_lock);
    for (i = 0; i < CHILD_MAX; i++) {
        if (children[i] == (add ? NULL : process)) {
            children[i] = add ? process : NULL;
            break;
        }
    }
    LeaveCriticalSection(&spawn_lock);
}

static void interrupt_all(void)
{
    int i;
    InterlockedExchange(&interrupted, 1);
    EnterCriticalSection(&spawn_lock);
    for (i = 0; i < CHILD_MAX; i++) {
        if (children[i])
            TerminateProcess(children[i], 130);
    }
    LeaveCriticalSection(&spawn_lock);
}

static void append_argument(char *line, size_t size, const char *arg)
{
    size_t n = strlen(line);
    const char *p;
    if (n && n + 1 < size)
        line[n++] = ' ';
    line[n] = 0;
    if (*arg && !strpbrk(arg, " \t\r\n\"*?")) {
        snprintf(line + n, size - n, "%s", arg);
        return;
    }
    if (n + 3 >= size)
        return;
    line[n++] = '"';
    for (p = arg;; p++) {
        size_t slashes = 0, i;
        while (*p == '\\') {
            p++;
            slashes++;
        }
        if (!*p || *p == '"')
            slashes = slashes * 2 + (*p == '"');
        for (i = 0; i < slashes && n + 2 < size; i++)
            line[n++] = '\\';
        if (!*p)
            break;
        if (n + 2 < size)
            line[n++] = *p;
    }
    line[n++] = '"';
    line[n] = 0;
}

static HANDLE spawn(const char *program, char *command_line, const char *classpath, HANDLE in, HANDLE out, HANDLE err)
{
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    HANDLE source[3], copy[3] = { NULL, NULL, NULL };
    BOOL ok;
    int i;
    source[0] = in;
    source[1] = out;
    source[2] = err;
    EnterCriticalSection(&spawn_lock);
    for (i = 0; i < 3; i++)
        DuplicateHandle(GetCurrentProcess(), source[i], GetCurrentProcess(), &copy[i], 0, TRUE, DUPLICATE_SAME_ACCESS);
    if (classpath)
        SetEnvironmentVariableA("CLASSPATH", classpath);
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = copy[0];
    startup.hStdOutput = copy[1];
    startup.hStdError = copy[2];
    ok = CreateProcessA(program, command_line, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process);
    for (i = 0; i < 3; i++) {
        if (copy[i])
            CloseHandle(copy[i]);
    }
    LeaveCriticalSection(&spawn_lock);
    if (!ok)
        return NULL;
    CloseHandle(process.hThread);
    track(process.hProcess, 1);
    return process.hProcess;
}

static int finish(HANDLE process)
{
    DWORD code = 1;
    WaitForSingleObject(process, INFINITE);
    GetExitCodeProcess(process, &code);
    track(process, 0);
    CloseHandle(process);
    return (int) code;
}

static int java_command(const char *name, char *jar, size_t jar_size, char *class_name, size_t class_size)
{
    char path[PATH_LEN], line[512];
    FILE *f;
    jar[0] = 0;
    class_name[0] = 0;
    if (strpbrk(name, "/\\:."))
        return 0;
    snprintf(path, sizeof(path), "%s\\system\\bin\\%s", image_root, name);
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = strstr(line, "CLASSPATH=");
        if (p && (p = strstr(p, "/framework/")) != NULL) {
            p += 11;
            snprintf(jar, jar_size, "/system/framework/%.*s", (int) strcspn(p, " \t\r\n\""), p);
        }
        p = strstr(line, "app_process");
        if (p && (p = strstr(p, "/bin ")) != NULL) {
            p += 5;
            snprintf(class_name, class_size, "%.*s", (int) strcspn(p, " \t\r\n\""), p);
        }
        if (jar[0] && class_name[0])
            break;
        if (line[0] == 0x7f)
            break;
    }
    fclose(f);
    return jar[0] && class_name[0];
}

static int run_program(Call *c, const char *program, const char *prefix, const char *classpath)
{
    static const size_t size = 32000;
    char path[PATH_LEN];
    char *line = (char *) calloc(1, size);
    HANDLE process;
    int i;
    if (!line)
        return 1;
    snprintf(path, sizeof(path), "%s\\%s", run_dir, program);
    snprintf(line, size, "\"%s\"%s%s", path, prefix ? " " : "", prefix ? prefix : "");
    for (i = 1; i < c->argc; i++)
        append_argument(line, size, c->argv[i]);
    process = spawn(path, line, classpath, c->in == default_in ? nul_handle : c->in, c->out, c->err);
    free(line);
    if (!process) {
        say(c->err, "sh: %s: cannot start\n", c->argv[0]);
        return 126;
    }
    return finish(process);
}

static int do_echo(Call *c)
{
    int i = 1, newline = 1;
    if (c->argc > 1 && !strcmp(c->argv[1], "-n")) {
        newline = 0;
        i = 2;
    }
    for (; i < c->argc; i++) {
        put(c->out, c->argv[i], strlen(c->argv[i]));
        if (i + 1 < c->argc)
            put(c->out, " ", 1);
    }
    if (newline)
        put(c->out, "\n", 1);
    return 0;
}

static int do_pwd(Call *c)
{
    say(c->out, "%s\n", cwd);
    return 0;
}

static int do_cd(Call *c)
{
    char android[PATH_LEN], host[PATH_LEN];
    const char *target = c->argc > 1 ? c->argv[1] : "/";
    DWORD attributes;
    if (!resolve(c, target, android, host))
        return 1;
    attributes = GetFileAttributesA(host);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        say(c->err, "cd: %s: not a directory\n", target);
        return 1;
    }
    strcpy(cwd, android);
    return 0;
}

static void list_entry(Call *c, const WIN32_FIND_DATAA *info, const char *name, int detail)
{
    SYSTEMTIME utc, local;
    int folder = (info->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    unsigned long long size = ((unsigned long long) info->nFileSizeHigh << 32) | info->nFileSizeLow;
    if (!detail) {
        say(c->out, "%s\n", name);
        return;
    }
    FileTimeToSystemTime(&info->ftLastWriteTime, &utc);
    SystemTimeToTzSpecificLocalTime(NULL, &utc, &local);
    say(c->out, "%s %10llu %04d-%02d-%02d %02d:%02d %s\n", folder ? "drwxrwx--x" : "-rw-rw----", folder ? 0ULL : size,
        local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute, name);
}

static int do_ls(Call *c)
{
    int detail = 0, all = 0, status = 0, targets = 0, i;
    for (i = 1; i < c->argc; i++) {
        if (c->argv[i][0] == '-') {
            detail |= strchr(c->argv[i], 'l') != NULL;
            all |= strchr(c->argv[i], 'a') != NULL;
        } else {
            targets++;
        }
    }
    for (i = 1; i <= c->argc; i++) {
        char android[PATH_LEN], host[PATH_LEN], pattern[PATH_LEN + 4];
        WIN32_FIND_DATAA info;
        HANDLE find;
        DWORD attributes;
        const char *name;
        if (i < c->argc) {
            if (c->argv[i][0] == '-')
                continue;
            name = c->argv[i];
        } else if (!targets) {
            name = ".";
        } else {
            break;
        }
        if (!resolve(c, name, android, host)) {
            status = 1;
            continue;
        }
        attributes = GetFileAttributesA(host);
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            say(c->err, "ls: %s: No such file or directory\n", name);
            status = 1;
            continue;
        }
        if (attributes & FILE_ATTRIBUTE_DIRECTORY)
            snprintf(pattern, sizeof(pattern), "%s\\*", host);
        else
            snprintf(pattern, sizeof(pattern), "%s", host);
        find = FindFirstFileA(pattern, &info);
        if (find == INVALID_HANDLE_VALUE)
            continue;
        do {
            if (!strcmp(info.cFileName, ".") || !strcmp(info.cFileName, ".."))
                continue;
            if (!all && info.cFileName[0] == '.' && (attributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            if (!strcmp(android, "/")) {
                char entry[PATH_LEN];
                snprintf(entry, sizeof(entry), "/%s", info.cFileName);
                if (!top_folder(entry))
                    continue;
            }
            list_entry(c, &info, attributes & FILE_ATTRIBUTE_DIRECTORY ? info.cFileName : name, detail);
        } while (!interrupted && FindNextFileA(find, &info));
        FindClose(find);
    }
    return status;
}

static HANDLE input_file(Call *c, const char *name)
{
    return open_android(name, 0, 0, c->err);
}

static int do_cat(Call *c)
{
    int status = 0, i;
    if (c->argc < 2) {
        copy_stream(c->in, c->out);
        return 0;
    }
    for (i = 1; i < c->argc; i++) {
        HANDLE h = input_file(c, c->argv[i]);
        if (h == INVALID_HANDLE_VALUE) {
            status = 1;
            continue;
        }
        copy_stream(h, c->out);
        CloseHandle(h);
    }
    return status;
}

static int line_options(Call *c, const char **file)
{
    int count = 10, i;
    *file = NULL;
    for (i = 1; i < c->argc; i++) {
        if (!strcmp(c->argv[i], "-n") && i + 1 < c->argc)
            count = atoi(c->argv[++i]);
        else if (c->argv[i][0] == '-')
            count = atoi(c->argv[i] + (c->argv[i][1] == 'n' ? 2 : 1));
        else
            *file = c->argv[i];
    }
    return count < 0 ? 0 : count > 100000 ? 100000 : count;
}

static int do_head_tail(Call *c)
{
    const char *file;
    int count = line_options(c, &file);
    int tail = !strcmp(c->argv[0], "tail");
    Source *source = (Source *) calloc(1, sizeof(Source));
    char **ring = tail && count ? (char **) calloc(count, sizeof(char *)) : NULL;
    char line[LINE_LEN];
    int total = 0, i;
    HANDLE h;
    if (!source || (tail && count && !ring))
        return 1;
    h = file ? input_file(c, file) : c->in;
    if (h == INVALID_HANDLE_VALUE) {
        free(source);
        free(ring);
        return 1;
    }
    source->handle = h;
    while (!interrupted && count && (tail || total < count) && next_line(source, line, sizeof(line))) {
        if (ring) {
            free(ring[total % count]);
            ring[total % count] = _strdup(line);
        } else if (!say(c->out, "%s\n", line)) {
            break;
        }
        total++;
    }
    if (ring) {
        for (i = total > count ? total - count : 0; i < total; i++)
            say(c->out, "%s\n", ring[i % count]);
        for (i = 0; i < count; i++)
            free(ring[i]);
        free(ring);
    }
    if (file)
        CloseHandle(h);
    free(source);
    return 0;
}

static int contains(const char *line, const char *pattern, int fold)
{
    size_t size = strlen(pattern);
    if (!size)
        return 1;
    for (; *line; line++) {
        if (fold ? !_strnicmp(line, pattern, size) : !strncmp(line, pattern, size))
            return 1;
    }
    return 0;
}

static int do_grep(Call *c)
{
    int fold = 0, invert = 0, counting = 0, matches = 0, first = 1, i;
    const char *pattern = NULL;
    const char *files[32];
    int file_count = 0;
    char line[LINE_LEN];
    for (i = 1; i < c->argc; i++) {
        if (c->argv[i][0] == '-' && c->argv[i][1] && !pattern) {
            fold |= strchr(c->argv[i], 'i') != NULL;
            invert |= strchr(c->argv[i], 'v') != NULL;
            counting |= strchr(c->argv[i], 'c') != NULL;
        } else if (!pattern) {
            pattern = c->argv[i];
        } else if (file_count < 32) {
            files[file_count++] = c->argv[i];
        }
    }
    if (!pattern) {
        say(c->err, "usage: grep [-ivc] text [file...]\n");
        return 2;
    }
    for (i = 0; i < (file_count ? file_count : 1); i++) {
        Source *source = (Source *) calloc(1, sizeof(Source));
        HANDLE h = file_count ? input_file(c, files[i]) : c->in;
        if (!source || h == INVALID_HANDLE_VALUE) {
            free(source);
            continue;
        }
        source->handle = h;
        while (!interrupted && next_line(source, line, sizeof(line))) {
            if (contains(line, pattern, fold) == invert)
                continue;
            matches++;
            if (!counting && !say(c->out, "%s\n", line)) {
                first = 0;
                break;
            }
        }
        if (file_count)
            CloseHandle(h);
        free(source);
        if (!first)
            break;
    }
    if (counting)
        say(c->out, "%d\n", matches);
    return matches ? 0 : 1;
}

static int do_wc(Call *c)
{
    const char *file = NULL;
    char buf[32768];
    unsigned long long lines = 0;
    DWORD got, i;
    HANDLE h;
    int k;
    for (k = 1; k < c->argc; k++) {
        if (c->argv[k][0] != '-')
            file = c->argv[k];
    }
    h = file ? input_file(c, file) : c->in;
    if (h == INVALID_HANDLE_VALUE)
        return 1;
    while (!interrupted && ReadFile(h, buf, sizeof(buf), &got, NULL) && got) {
        for (i = 0; i < got; i++)
            lines += buf[i] == '\n';
    }
    if (file)
        CloseHandle(h);
    say(c->out, "%llu\n", lines);
    return 0;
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

static int do_mkdir(Call *c)
{
    int parents = 0, status = 0, i;
    for (i = 1; i < c->argc; i++) {
        char android[PATH_LEN], host[PATH_LEN];
        if (c->argv[i][0] == '-') {
            parents |= strchr(c->argv[i], 'p') != NULL;
            continue;
        }
        if (!resolve_writable(c, c->argv[i], android, host)) {
            status = 1;
            continue;
        }
        if (parents)
            make_parents(host);
        if (!CreateDirectoryA(host, NULL) && !(parents && GetLastError() == ERROR_ALREADY_EXISTS)) {
            say(c->err, "mkdir: %s: cannot create\n", c->argv[i]);
            status = 1;
        }
    }
    return status;
}

static int remove_tree(const char *host)
{
    char pattern[PATH_LEN + 4], child[PATH_LEN + MAX_PATH];
    WIN32_FIND_DATAA info;
    HANDLE find;
    DWORD attributes = GetFileAttributesA(host);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return 0;
    if (attributes & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesA(host, attributes & ~FILE_ATTRIBUTE_READONLY);
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return DeleteFileA(host) != 0;
    if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        snprintf(pattern, sizeof(pattern), "%s\\*", host);
        find = FindFirstFileA(pattern, &info);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!strcmp(info.cFileName, ".") || !strcmp(info.cFileName, ".."))
                    continue;
                snprintf(child, sizeof(child), "%s\\%s", host, info.cFileName);
                remove_tree(child);
            } while (FindNextFileA(find, &info));
            FindClose(find);
        }
    }
    return RemoveDirectoryA(host) != 0;
}

static int do_rm(Call *c)
{
    int recursive = 0, force = 0, status = 0, i;
    for (i = 1; i < c->argc; i++) {
        char android[PATH_LEN], host[PATH_LEN];
        DWORD attributes;
        if (c->argv[i][0] == '-') {
            recursive |= strchr(c->argv[i], 'r') != NULL || strchr(c->argv[i], 'R') != NULL;
            force |= strchr(c->argv[i], 'f') != NULL;
            continue;
        }
        if (!resolve_writable(c, c->argv[i], android, host)) {
            status = 1;
            continue;
        }
        attributes = GetFileAttributesA(host);
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            if (!force) {
                say(c->err, "rm: %s: No such file or directory\n", c->argv[i]);
                status = 1;
            }
            continue;
        }
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) && !recursive && strcmp(c->argv[0], "rmdir")) {
            say(c->err, "rm: %s: is a directory\n", c->argv[i]);
            status = 1;
            continue;
        }
        if (!strcmp(c->argv[0], "rmdir") ? !RemoveDirectoryA(host) : !remove_tree(host)) {
            say(c->err, "%s: %s: cannot remove\n", c->argv[0], c->argv[i]);
            status = 1;
        }
    }
    return status;
}

static int do_cp_mv(Call *c)
{
    char from[PATH_LEN], from_host[PATH_LEN], to[PATH_LEN], to_host[PATH_LEN];
    char final_host[PATH_LEN + MAX_PATH];
    int moving = !strcmp(c->argv[0], "mv");
    int first = 1;
    DWORD attributes;
    while (first < c->argc && c->argv[first][0] == '-')
        first++;
    if (c->argc - first != 2) {
        say(c->err, "usage: %s source target\n", c->argv[0]);
        return 1;
    }
    if (moving ? !resolve_writable(c, c->argv[first], from, from_host) : !resolve(c, c->argv[first], from, from_host))
        return 1;
    if (!resolve_writable(c, c->argv[first + 1], to, to_host))
        return 1;
    attributes = GetFileAttributesA(to_host);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
        snprintf(final_host, sizeof(final_host), "%s\\%s", to_host, strrchr(from, '/') + 1);
    else
        snprintf(final_host, sizeof(final_host), "%s", to_host);
    if (moving ? !MoveFileExA(from_host, final_host, MOVEFILE_REPLACE_EXISTING) : !CopyFileA(from_host, final_host, FALSE)) {
        say(c->err, "%s: cannot %s %s\n", c->argv[0], moving ? "move" : "copy", c->argv[first]);
        return 1;
    }
    return 0;
}

static int do_touch(Call *c)
{
    int status = 0, i;
    for (i = 1; i < c->argc; i++) {
        char android[PATH_LEN], host[PATH_LEN];
        SYSTEMTIME now;
        FILETIME stamp;
        HANDLE h;
        if (!resolve_writable(c, c->argv[i], android, host)) {
            status = 1;
            continue;
        }
        h = CreateFileA(host, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            say(c->err, "touch: %s: cannot create\n", c->argv[i]);
            status = 1;
            continue;
        }
        GetSystemTime(&now);
        SystemTimeToFileTime(&now, &stamp);
        SetFileTime(h, NULL, NULL, &stamp);
        CloseHandle(h);
    }
    return status;
}

typedef struct {
    char name[96];
    char value[160];
} Prop;

static int load_props(Prop *props)
{
    static const char *const files[] = {
        "\\default.prop", "\\system\\build.prop", "\\data\\local.prop", "\\data\\hardware.prop", "\\data\\persist.prop"
    };
    int count = 0, i, k;
    for (i = 0; i < 5; i++) {
        char path[PATH_LEN], line[512];
        FILE *f;
        snprintf(path, sizeof(path), "%s%s", image_root, files[i]);
        f = fopen(path, "rb");
        if (!f)
            continue;
        while (fgets(line, sizeof(line), f)) {
            char *equals;
            line[strcspn(line, "\r\n")] = 0;
            equals = strchr(line, '=');
            if (line[0] == '#' || !equals || equals == line)
                continue;
            *equals = 0;
            for (k = 0; k < count && strcmp(props[k].name, line); k++)
                ;
            if (k == PROP_MAX)
                continue;
            snprintf(props[k].name, sizeof(props[k].name), "%s", line);
            snprintf(props[k].value, sizeof(props[k].value), "%s", equals + 1);
            if (k == count)
                count++;
        }
        fclose(f);
    }
    return count;
}

static int compare_props(const void *a, const void *b)
{
    return strcmp(((const Prop *) a)->name, ((const Prop *) b)->name);
}

static int do_getprop(Call *c)
{
    Prop *props = (Prop *) calloc(PROP_MAX, sizeof(Prop));
    int count, i;
    if (!props)
        return 1;
    count = load_props(props);
    if (c->argc > 1) {
        for (i = 0; i < count && strcmp(props[i].name, c->argv[1]); i++)
            ;
        say(c->out, "%s\n", i < count ? props[i].value : c->argc > 2 ? c->argv[2] : "");
    } else {
        qsort(props, count, sizeof(Prop), compare_props);
        for (i = 0; i < count; i++) {
            if (!say(c->out, "[%s]: [%s]\n", props[i].name, props[i].value))
                break;
        }
    }
    free(props);
    return 0;
}

static int do_setprop(Call *c)
{
    char path[PATH_LEN];
    FILE *f;
    if (c->argc != 3 || strpbrk(c->argv[1], "=\r\n") || strpbrk(c->argv[2], "\r\n")) {
        say(c->err, "usage: setprop name value\n");
        return 1;
    }
    if (strncmp(c->argv[1], "persist.", 8)) {
        say(c->err, "setprop: only persist.* properties can be changed from the shell\n");
        return 1;
    }
    snprintf(path, sizeof(path), "%s\\data\\persist.prop", image_root);
    f = fopen(path, "ab");
    if (!f)
        return 1;
    fprintf(f, "%s=%s\n", c->argv[1], c->argv[2]);
    fclose(f);
    return 0;
}

static int own_process(DWORD pid, HANDLE *process, DWORD access)
{
    char path[PATH_LEN];
    DWORD size = sizeof(path);
    size_t base = strlen(run_dir);
    *process = OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!*process)
        return 0;
    if (QueryFullProcessImageNameA(*process, 0, path, &size) && !_strnicmp(path, run_dir, base) && path[base] == '\\')
        return 1;
    CloseHandle(*process);
    return 0;
}

static int do_kill(Call *c)
{
    int status = 0, i;
    for (i = 1; i < c->argc; i++) {
        HANDLE process;
        if (c->argv[i][0] == '-')
            continue;
        if (!own_process((DWORD) strtoul(c->argv[i], NULL, 10), &process, PROCESS_TERMINATE)) {
            say(c->err, "kill: %s: no such Android process\n", c->argv[i]);
            status = 1;
            continue;
        }
        TerminateProcess(process, 137);
        CloseHandle(process);
    }
    return status;
}

static int do_ps(Call *c)
{
    char path[PATH_LEN], command[PATH_LEN + 64], line[LINE_LEN];
    HANDLE read_end, write_end, process;
    PROCESSENTRY32 entry;
    HANDLE snapshot;
    Source *source;
    say(c->out, "USER       PID    NAME\n");
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    entry.dwSize = sizeof(entry);
    if (snapshot != INVALID_HANDLE_VALUE && Process32First(snapshot, &entry)) {
        do {
            HANDLE own;
            if (!_stricmp(entry.szExeFile, "app_process.exe") || !own_process(entry.th32ProcessID, &own, 0))
                continue;
            CloseHandle(own);
            say(c->out, "%-10s %-6lu %.*s\n", "native", entry.th32ProcessID,
                (int) strcspn(entry.szExeFile, "."), entry.szExeFile);
        } while (Process32Next(snapshot, &entry));
    }
    if (snapshot != INVALID_HANDLE_VALUE)
        CloseHandle(snapshot);
    source = (Source *) calloc(1, sizeof(Source));
    if (!source || !CreatePipe(&read_end, &write_end, NULL, 1 << 20)) {
        free(source);
        return 1;
    }
    snprintf(path, sizeof(path), "%s\\dumpsys.exe", run_dir);
    snprintf(command, sizeof(command), "\"%s\" activity processes", path);
    process = spawn(path, command, NULL, nul_handle, write_end, nul_handle);
    CloseHandle(write_end);
    source->handle = read_end;
    while (process && next_line(source, line, sizeof(line))) {
        char *p = strstr(line, "PID #");
        char *record = p ? strstr(p, "ProcessRecord{") : NULL;
        char *colon = record ? strchr(record, ':') : NULL;
        char *slash = colon ? strrchr(colon, '/') : NULL;
        if (!slash)
            continue;
        *slash = 0;
        say(c->out, "%-10.*s %-6d %s\n", (int) strcspn(slash + 1, "}"), slash + 1, atoi(p + 5), colon + 1);
    }
    CloseHandle(read_end);
    free(source);
    if (process)
        finish(process);
    return 0;
}

typedef struct {
    char name[MAX_PATH];
    long long offset;
    char part[2048];
    size_t used;
} LogFile;

typedef struct {
    char tag[64];
    int level;
} Rule;

typedef struct {
    Rule rules[RULE_MAX];
    int count;
    int fallback;
    int keep;
    char **ring;
    int total;
} Filter;

static int level_of(char letter)
{
    const char *order = "VDIWEFS";
    const char *found = letter ? strchr(order, letter >= 'a' ? letter - 32 : letter) : NULL;
    return found ? (int) (found - order) : -1;
}

static void add_rule(Filter *filter, const char *spec)
{
    const char *colon = strrchr(spec, ':');
    int level = colon ? level_of(colon[1]) : 0;
    size_t size = colon ? (size_t) (colon - spec) : strlen(spec);
    if (level < 0)
        return;
    if (size == 1 && spec[0] == '*') {
        filter->fallback = level;
        return;
    }
    if (filter->count < RULE_MAX) {
        snprintf(filter->rules[filter->count].tag, 64, "%.*s", (int) size, spec);
        filter->rules[filter->count++].level = level;
    }
}

static int passes(const Filter *filter, const char *line)
{
    int level, i;
    size_t size;
    if (!line[0] || line[1] != '/' || (level = level_of(line[0])) < 0)
        return filter->fallback == 0;
    size = strcspn(line + 2, "(");
    while (size && line[2 + size - 1] == ' ')
        size--;
    for (i = 0; i < filter->count; i++) {
        if (strlen(filter->rules[i].tag) == size && !strncmp(filter->rules[i].tag, line + 2, size))
            return level >= filter->rules[i].level;
    }
    return level >= filter->fallback;
}

static int emit_line(Call *c, Filter *filter, const char *line)
{
    if (!passes(filter, line))
        return 1;
    if (filter->keep) {
        free(filter->ring[filter->total % filter->keep]);
        filter->ring[filter->total++ % filter->keep] = _strdup(line);
        return 1;
    }
    return say(c->out, "%s\n", line);
}

static int read_log(Call *c, Filter *filter, const char *folder, LogFile *log)
{
    char path[PATH_LEN + MAX_PATH], buf[16384];
    LARGE_INTEGER size, position;
    DWORD got, i;
    HANDLE h;
    int ok = 1;
    snprintf(path, sizeof(path), "%s\\%s", folder, log->name);
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return 1;
    if (GetFileSizeEx(h, &size) && size.QuadPart < log->offset) {
        log->offset = 0;
        log->used = 0;
    }
    position.QuadPart = log->offset;
    SetFilePointerEx(h, position, NULL, FILE_BEGIN);
    while (ok && !interrupted && ReadFile(h, buf, sizeof(buf), &got, NULL) && got) {
        log->offset += got;
        for (i = 0; ok && i < got; i++) {
            if (buf[i] == '\n') {
                if (log->used && log->part[log->used - 1] == '\r')
                    log->used--;
                log->part[log->used] = 0;
                log->used = 0;
                ok = emit_line(c, filter, log->part);
            } else if (log->used + 1 < sizeof(log->part)) {
                log->part[log->used++] = buf[i];
            }
        }
    }
    CloseHandle(h);
    return ok;
}

static int do_logcat(Call *c)
{
    char folder[PATH_LEN], pattern[PATH_LEN + 16];
    LogFile *logs = (LogFile *) calloc(LOG_MAX, sizeof(LogFile));
    Filter filter;
    int count = 0, dump = 0, i, ok = 1;
    if (!logs)
        return 1;
    memset(&filter, 0, sizeof(filter));
    for (i = 1; i < c->argc; i++) {
        const char *arg = c->argv[i];
        if (!strcmp(arg, "-d")) {
            dump = 1;
        } else if (!strcmp(arg, "-c")) {
            free(logs);
            return 0;
        } else if (!strcmp(arg, "-s")) {
            filter.fallback = level_of('S');
        } else if (!strcmp(arg, "-t") && i + 1 < c->argc) {
            filter.keep = atoi(c->argv[++i]);
            dump = 1;
        } else if (!strcmp(arg, "-v") || !strcmp(arg, "-b") || !strcmp(arg, "-f")) {
            i++;
        } else if (arg[0] != '-') {
            add_rule(&filter, arg);
        }
    }
    if (filter.keep < 0 || filter.keep > 100000)
        filter.keep = 100000;
    if (filter.keep && !(filter.ring = (char **) calloc(filter.keep, sizeof(char *)))) {
        free(logs);
        return 1;
    }
    snprintf(folder, sizeof(folder), "%s\\..\\output\\logs", image_root);
    snprintf(pattern, sizeof(pattern), "%s\\*.err.txt", folder);
    do {
        WIN32_FIND_DATAA info;
        HANDLE find = FindFirstFileA(pattern, &info);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (strstr(info.cFileName, ".prev.") || !strncmp(info.cFileName, "run_command", 11))
                    continue;
                for (i = 0; i < count && strcmp(logs[i].name, info.cFileName); i++)
                    ;
                if (i == count && count < LOG_MAX)
                    snprintf(logs[count++].name, MAX_PATH, "%s", info.cFileName);
            } while (FindNextFileA(find, &info));
            FindClose(find);
        }
        for (i = 0; ok && i < count; i++)
            ok = read_log(c, &filter, folder, &logs[i]);
        if (!dump && ok)
            Sleep(200);
    } while (!dump && ok && !interrupted);
    if (filter.ring) {
        for (i = filter.total > filter.keep ? filter.total - filter.keep : 0; i < filter.total; i++)
            say(c->out, "%s\n", filter.ring[i % filter.keep]);
        for (i = 0; i < filter.keep; i++)
            free(filter.ring[i]);
        free(filter.ring);
    }
    free(logs);
    return 0;
}

static int do_sleep(Call *c)
{
    double seconds = c->argc > 1 ? atof(c->argv[1]) : 0;
    DWORD left = seconds > 0 ? (DWORD) (seconds * 1000) : 0;
    while (left && !interrupted) {
        DWORD step = left > 50 ? 50 : left;
        Sleep(step);
        left -= step;
    }
    return 0;
}

static int do_identity(Call *c)
{
    if (!strcmp(c->argv[0], "whoami"))
        say(c->out, "root\n");
    else if (!strcmp(c->argv[0], "id"))
        say(c->out, "uid=0(root) gid=0(root)\n");
    else if (c->argc > 1 && !strcmp(c->argv[1], "-a"))
        say(c->out, "Linux localhost Windows-NT i686 AndroidPort\n");
    else
        say(c->out, "Linux\n");
    return 0;
}

static int do_date(Call *c)
{
    char text[64];
    time_t now = time(NULL);
    strftime(text, sizeof(text), "%a %b %d %H:%M:%S %Y", localtime(&now));
    say(c->out, "%s\n", text);
    return 0;
}

static int do_export(Call *c)
{
    int i;
    for (i = 1; i < c->argc; i++) {
        char *equals = strchr(c->argv[i], '=');
        if (!equals) {
            if (!strcmp(c->argv[0], "unset"))
                SetEnvironmentVariableA(c->argv[i], NULL);
            continue;
        }
        *equals = 0;
        EnterCriticalSection(&spawn_lock);
        SetEnvironmentVariableA(c->argv[i], equals + 1);
        LeaveCriticalSection(&spawn_lock);
        *equals = '=';
    }
    return 0;
}

static int do_exit(Call *c)
{
    leaving = c->argc > 1 ? atoi(c->argv[1]) : last_status;
    return leaving;
}

static int shift_call(Call *c, int count)
{
    int i;
    for (i = 0; i < count; i++)
        free(c->argv[i]);
    memmove(c->argv, c->argv + count, (c->argc - count + 1) * sizeof(char *));
    c->argc -= count;
    return run_call(c);
}

static int do_exec(Call *c)
{
    int status;
    if (c->argc < 2)
        return 0;
    status = shift_call(c, 1);
    leaving = status;
    return status;
}

static int do_su(Call *c)
{
    if (c->argc < 2)
        return 0;
    return shift_call(c, !strcmp(c->argv[1], "-c") || !strcmp(c->argv[1], "0") || !strcmp(c->argv[1], "root") ? 2 : 1);
}

static int do_sh(Call *c)
{
    if (c->argc > 2 && !strcmp(c->argv[1], "-c")) {
        run_line(c->argv[2], c->in, c->out, c->err);
        return last_status;
    }
    say(c->err, "usage: sh -c command\n");
    return 1;
}

static int do_clear(Call *c)
{
    say(c->out, "\x1b[H\x1b[2J");
    return 0;
}

static int do_true(Call *c)
{
    return !strcmp(c->argv[0], "false");
}

static int do_help(Call *c);

static int do_reboot(Call *c)
{
    const char *reason = c->argc > 1 ? c->argv[1] : "";
    power_request(!strcmp(reason, "-p") ? "shutdown" : !strcmp(reason, "recovery") ? "recovery" : "reboot");
    return 0;
}

static const struct {
    const char *name;
    int (*run)(Call *);
} builtins[] = {
    { "cat", do_cat }, { "cd", do_cd }, { "clear", do_clear }, { "cp", do_cp_mv }, { "date", do_date },
    { "echo", do_echo }, { "exec", do_exec }, { "exit", do_exit }, { "export", do_export }, { "false", do_true },
    { "getprop", do_getprop }, { "grep", do_grep }, { "head", do_head_tail }, { "help", do_help }, { "id", do_identity },
    { "kill", do_kill }, { "logcat", do_logcat }, { "ls", do_ls }, { "mkdir", do_mkdir }, { "mv", do_cp_mv },
    { "ps", do_ps }, { "pwd", do_pwd }, { "reboot", do_reboot }, { "rm", do_rm }, { "rmdir", do_rm }, { "setprop", do_setprop },
    { "sh", do_sh }, { "sleep", do_sleep }, { "su", do_su }, { "tail", do_head_tail }, { "touch", do_touch },
    { "true", do_true }, { "uname", do_identity }, { "unset", do_export }, { "wc", do_wc }, { "whoami", do_identity }
};

static int do_help(Call *c)
{
    unsigned int i;
    for (i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++)
        say(c->out, "%s ", builtins[i].name);
    say(c->out, "\nAndroid commands: am pm input ime svc wm content monkey dumpsys service\n");
    return 0;
}

static int run_call(Call *c)
{
    char jar[256], class_name[256], prefix[320];
    const char *name;
    unsigned int i;
    if (!c->argc)
        return 0;
    name = c->argv[0];
    if (!strncmp(name, "/system/bin/", 12) || !strncmp(name, "/system/xbin/", 13))
        name = strrchr(name, '/') + 1;
    for (i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
        if (!strcmp(name, builtins[i].name))
            return builtins[i].run(c);
    }
    if (!strcmp(name, "dumpsys") || !strcmp(name, "service")) {
        char program[32];
        snprintf(program, sizeof(program), "%s.exe", name);
        return run_program(c, program, NULL, NULL);
    }
    if (java_command(name, jar, sizeof(jar), class_name, sizeof(class_name))) {
        snprintf(prefix, sizeof(prefix), "-Xrs -Xint:fast /system/bin %s", class_name);
        return run_program(c, "app_process.exe", prefix, jar);
    }
    say(c->err, "sh: %s: not found\n", c->argv[0]);
    return 127;
}

static int tokenize(const char *line, Token *tokens, char *store)
{
    static const struct { const char *text; int op; } operators[] = {
        { "2>&1", OP_ERR_OUT }, { "2>>", OP_ERR_APPEND }, { "&&", OP_AND }, { "||", OP_OR }, { ">>", OP_APPEND },
        { "2>", OP_ERR }, { ";", OP_SEQ }, { "\n", OP_SEQ }, { "&", OP_SEQ }, { "|", OP_PIPE }, { ">", OP_OUT }, { "<", OP_IN }
    };
    const char *p = line;
    int count = 0;
    while (*p && count < TOKEN_MAX) {
        unsigned int i;
        char quote = 0;
        while (*p == ' ' || *p == '\t' || *p == '\r')
            p++;
        if (!*p)
            break;
        if (*p == '#') {
            while (*p && *p != '\n')
                p++;
            continue;
        }
        for (i = 0; i < sizeof(operators) / sizeof(operators[0]); i++) {
            if (!strncmp(p, operators[i].text, strlen(operators[i].text)))
                break;
        }
        if (i < sizeof(operators) / sizeof(operators[0])) {
            tokens[count].op = operators[i].op;
            tokens[count++].text = NULL;
            p += strlen(operators[i].text);
            continue;
        }
        tokens[count].op = OP_WORD;
        tokens[count++].text = store;
        while (*p && (quote || !strchr(" \t\r\n;&|<>", *p))) {
            if (quote) {
                if (*p == quote)
                    quote = 0;
                else if (quote == '"' && *p == '\\' && p[1])
                    *store++ = *p++;
            } else if (*p == '\'' || *p == '"') {
                quote = *p;
            } else if (*p == '\\' && p[1]) {
                *store++ = *p++;
            }
            *store++ = *p++;
        }
        *store++ = 0;
    }
    return count;
}

static int expand(const char *raw, char *out, size_t size)
{
    size_t n = 0;
    char quote = 0;
    int wild = 0;
    const char *p = raw;
    while (*p && n + 1 < size) {
        if (quote == '\'') {
            if (*p == '\'')
                quote = 0;
            else
                out[n++] = *p;
            p++;
        } else if (*p == '\\' && p[1] && (!quote || strchr("$\"\\", p[1]))) {
            out[n++] = p[1];
            p += 2;
        } else if (*p == '\'' && !quote) {
            quote = '\'';
            p++;
        } else if (*p == '"') {
            quote = quote ? 0 : '"';
            p++;
        } else if (*p == '$' && p[1] == '?') {
            n += (size_t) snprintf(out + n, size - n, "%d", last_status);
            p += 2;
        } else if (*p == '$' && (p[1] == '{' || p[1] == '_' || (p[1] | 32) >= 'a')) {
            char name[128], value[2048];
            size_t k = 0;
            int braced = p[1] == '{';
            DWORD got;
            p += braced ? 2 : 1;
            while (k + 1 < sizeof(name) && (*p == '_' || (*p >= '0' && *p <= '9') || ((*p | 32) >= 'a' && (*p | 32) <= 'z')))
                name[k++] = *p++;
            name[k] = 0;
            if (braced && *p == '}')
                p++;
            got = GetEnvironmentVariableA(name, value, sizeof(value));
            if (got && got < sizeof(value))
                n += (size_t) snprintf(out + n, size - n, "%s", value);
        } else {
            wild |= !quote && (*p == '*' || *p == '?');
            out[n++] = *p++;
        }
        if (n >= size)
            n = size - 1;
    }
    out[n] = 0;
    return wild;
}

static void add_word(Call *c, const char *word)
{
    if (c->argc < WORD_MAX) {
        c->argv[c->argc++] = _strdup(word);
        c->argv[c->argc] = NULL;
    }
}

static void add_matches(Call *c, const char *word)
{
    char android[PATH_LEN], host[PATH_LEN], found[PATH_LEN + MAX_PATH];
    const char *slash = strrchr(word, '/');
    WIN32_FIND_DATAA info;
    HANDLE find;
    int added = 0;
    size_t prefix = slash ? (size_t) (slash - word + 1) : 0;
    if (normalize_path(cwd, word, android)) {
        host_path(android, host, sizeof(host));
        find = FindFirstFileA(host, &info);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!strcmp(info.cFileName, ".") || !strcmp(info.cFileName, ".."))
                    continue;
                snprintf(found, sizeof(found), "%.*s%s", (int) prefix, word, info.cFileName);
                add_word(c, found);
                added++;
            } while (FindNextFileA(find, &info));
            FindClose(find);
        }
    }
    if (!added)
        add_word(c, word);
}

static int build_call(Token *tokens, int count, Call *c, HANDLE in, HANDLE out, HANDLE err)
{
    char word[LINE_LEN];
    int i;
    c->in = in;
    c->out = out;
    c->err = err;
    if (c->pipe_in)
        c->in = c->pipe_in;
    if (c->pipe_out)
        c->out = c->pipe_out;
    for (i = 0; i < count; i++) {
        int op = tokens[i].op;
        HANDLE h;
        if (op == OP_WORD) {
            if (expand(tokens[i].text, word, sizeof(word)))
                add_matches(c, word);
            else
                add_word(c, word);
            continue;
        }
        if (op == OP_ERR_OUT) {
            c->err = c->out;
            continue;
        }
        if (i + 1 >= count || tokens[i + 1].op != OP_WORD || c->opened_count >= 8) {
            say(c->err, "sh: syntax error\n");
            return 0;
        }
        expand(tokens[++i].text, word, sizeof(word));
        h = open_android(word, op != OP_IN, op == OP_APPEND || op == OP_ERR_APPEND, c->err);
        if (h == INVALID_HANDLE_VALUE)
            return 0;
        c->opened[c->opened_count++] = h;
        if (op == OP_IN)
            c->in = h;
        else if (op == OP_OUT || op == OP_APPEND)
            c->out = h;
        else
            c->err = h;
    }
    return 1;
}

static void release_call(Call *c)
{
    int i;
    for (i = 0; i < c->argc; i++)
        free(c->argv[i]);
    for (i = 0; i < c->opened_count; i++)
        CloseHandle(c->opened[i]);
    if (c->pipe_in)
        CloseHandle(c->pipe_in);
    if (c->pipe_out)
        CloseHandle(c->pipe_out);
    c->pipe_in = NULL;
    c->pipe_out = NULL;
}

static DWORD WINAPI stage_thread(LPVOID argument)
{
    Call *c = (Call *) argument;
    c->status = run_call(c);
    release_call(c);
    return 0;
}

static int run_pipeline(Token *tokens, int count, HANDLE in, HANDLE out, HANDLE err)
{
    Call *calls;
    HANDLE threads[STAGE_MAX];
    int starts[STAGE_MAX + 1];
    int stages = 1, i, status = 1, ready = 1;
    starts[0] = 0;
    for (i = 0; i < count; i++) {
        if (tokens[i].op == OP_PIPE && stages < STAGE_MAX)
            starts[stages++] = i + 1;
    }
    starts[stages] = count + 1;
    calls = (Call *) calloc(stages, sizeof(Call));
    if (!calls)
        return 1;
    for (i = 0; i + 1 < stages; i++) {
        HANDLE read_end, write_end;
        if (!CreatePipe(&read_end, &write_end, NULL, 65536)) {
            ready = 0;
            break;
        }
        calls[i].pipe_out = write_end;
        calls[i + 1].pipe_in = read_end;
    }
    for (i = 0; ready && i < stages; i++)
        ready = build_call(tokens + starts[i], starts[i + 1] - starts[i] - 1, &calls[i], in, out, err);
    if (!ready) {
        for (i = 0; i < stages; i++)
            release_call(&calls[i]);
    } else if (stages == 1) {
        status = run_call(&calls[0]);
        release_call(&calls[0]);
    } else {
        for (i = 0; i < stages; i++)
            threads[i] = CreateThread(NULL, 0, stage_thread, &calls[i], 0, NULL);
        for (i = 0; i < stages; i++) {
            if (threads[i]) {
                WaitForSingleObject(threads[i], INFINITE);
                CloseHandle(threads[i]);
            }
        }
        status = calls[stages - 1].status;
    }
    free(calls);
    return status;
}

static void run_line(const char *line, HANDLE in, HANDLE out, HANDLE err)
{
    Token *tokens = (Token *) calloc(TOKEN_MAX, sizeof(Token));
    char *store = (char *) calloc(2, strlen(line) + 2);
    int count, i = 0, skip = 0;
    if (tokens && store) {
        count = tokenize(line, tokens, store);
        while (i < count && leaving < 0 && !interrupted) {
            int end = i;
            while (end < count && tokens[end].op != OP_SEQ && tokens[end].op != OP_AND && tokens[end].op != OP_OR)
                end++;
            if (!skip && end > i)
                last_status = run_pipeline(tokens + i, end - i, in, out, err);
            if (end < count)
                skip = (tokens[end].op == OP_AND && last_status != 0) || (tokens[end].op == OP_OR && last_status == 0);
            i = end + 1;
        }
    }
    free(tokens);
    free(store);
}

static unsigned char queue[65536];
static size_t queue_head, queue_tail;
static int queue_closed;
static CRITICAL_SECTION queue_lock;
static CONDITION_VARIABLE queue_ready;

static DWORD WINAPI reader_thread(LPVOID argument)
{
    HANDLE in = (HANDLE) argument;
    unsigned char buf[512];
    DWORD got, i;
    while (ReadFile(in, buf, sizeof(buf), &got, NULL) && got) {
        for (i = 0; i < got; i++) {
            if (buf[i] == 3 && running) {
                interrupt_all();
                continue;
            }
            EnterCriticalSection(&queue_lock);
            if (queue_head - queue_tail < sizeof(queue))
                queue[queue_head++ % sizeof(queue)] = buf[i];
            LeaveCriticalSection(&queue_lock);
            WakeConditionVariable(&queue_ready);
        }
    }
    EnterCriticalSection(&queue_lock);
    queue_closed = 1;
    LeaveCriticalSection(&queue_lock);
    WakeConditionVariable(&queue_ready);
    return 0;
}

static int read_key(void)
{
    int key = -1;
    EnterCriticalSection(&queue_lock);
    while (queue_head == queue_tail && !queue_closed)
        SleepConditionVariableCS(&queue_ready, &queue_lock, INFINITE);
    if (queue_head != queue_tail)
        key = queue[queue_tail++ % sizeof(queue)];
    LeaveCriticalSection(&queue_lock);
    return key;
}

static void replace_line(HANDLE out, char *line, size_t *used, const char *text)
{
    size_t i;
    for (i = 0; i < *used; i++) {
        if ((line[i] & 0xC0) != 0x80)
            put(out, "\b \b", 3);
    }
    snprintf(line, LINE_LEN, "%s", text);
    *used = strlen(line);
    put(out, line, *used);
}

static int edit_line(HANDLE out, char *line)
{
    static char history[HISTORY_MAX][LINE_LEN];
    static int history_count;
    static int after_return;
    int browse = history_count;
    size_t used = 0;
    for (;;) {
        int key = read_key();
        if (key < 0)
            return 0;
        if (key == '\n' && after_return) {
            after_return = 0;
            continue;
        }
        after_return = key == '\r';
        if (key == '\r' || key == '\n') {
            put(out, "\n", 1);
            break;
        }
        if (key == 3) {
            put(out, "^C\n", 3);
            used = 0;
            break;
        }
        if (key == 4 && !used)
            return 0;
        if (key == 8 || key == 127) {
            if (used) {
                while (used && (line[--used] & 0xC0) == 0x80)
                    ;
                put(out, "\b \b", 3);
            }
            continue;
        }
        if (key == 27) {
            int bracket = read_key();
            int code = bracket == '[' || bracket == 'O' ? read_key() : 0;
            if (code == 'A' && browse > 0 && history_count - browse < HISTORY_MAX - 1) {
                browse--;
                replace_line(out, line, &used, history[browse % HISTORY_MAX]);
            } else if (code == 'B' && browse < history_count) {
                browse++;
                replace_line(out, line, &used, browse < history_count ? history[browse % HISTORY_MAX] : "");
            }
            continue;
        }
        if (key >= 32 && used + 1 < LINE_LEN) {
            char byte = (char) key;
            line[used++] = byte;
            put(out, &byte, 1);
        }
    }
    line[used] = 0;
    if (used)
        snprintf(history[history_count++ % HISTORY_MAX], LINE_LEN, "%s", line);
    return 1;
}

int main(int argc, char **argv)
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes), NULL, FALSE };
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    static char line[LINE_LEN];
    init_paths();
    InitializeCriticalSection(&spawn_lock);
    InitializeCriticalSection(&queue_lock);
    InitializeConditionVariable(&queue_ready);
    SetEnvironmentVariableA("ANDROID_LOG_TAGS", "*:f");
    nul_handle = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
                             OPEN_EXISTING, 0, NULL);
    if (argc > 2 && !strcmp(argv[1], "-c")) {
        default_in = in;
        run_line(argv[2], in, out, err);
        return leaving >= 0 ? leaving : last_status;
    }
    default_in = nul_handle;
    tty = argc > 1 && !strcmp(argv[1], "-i");
    if (tty) {
        CloseHandle(CreateThread(NULL, 0, reader_thread, in, 0, NULL));
        while (leaving < 0) {
            say(out, "root@android:%s # ", cwd);
            if (!edit_line(out, line))
                break;
            InterlockedExchange(&interrupted, 0);
            InterlockedExchange(&running, 1);
            run_line(line, nul_handle, out, err);
            InterlockedExchange(&running, 0);
        }
    } else {
        Source *source = (Source *) calloc(1, sizeof(Source));
        if (!source)
            return 1;
        source->handle = in;
        while (leaving < 0 && next_line(source, line, sizeof(line)))
            run_line(line, nul_handle, out, err);
        free(source);
    }
    return leaving >= 0 ? leaving : last_status;
}
