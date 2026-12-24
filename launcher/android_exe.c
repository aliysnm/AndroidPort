#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ntsecapi.h>
#include <shellapi.h>
#include <wchar.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "../binder/protocol.h"
#include "../surface/setup.h"

#define PATH_LEN 1024
#define SCREEN_DENSITY 160
#define RESTART_LIMIT 2
#define RESULT_CRASHED 2
#define RESULT_SHUTDOWN 3
#define RESULT_REBOOT 4
#define RESULT_RECOVERY 5
#define WIDE_PATH 2048
#define MODEM_PIPE "\\\\.\\pipe\\compat-socket_ops-modemd"

static char root[PATH_LEN];
static char run[PATH_LEN];
static char logs[PATH_LEN];
static HANDLE job_object;
static HANDLE power_events[3];

static void file_path(char *dest, const char *body, const char *extra)
{
    snprintf(dest, PATH_LEN, "%s\\%s", body, extra);
}

static int file_exists(const char *file_ops)
{
    return GetFileAttributesA(file_ops) != INVALID_FILE_ATTRIBUTES;
}

typedef struct {
    int width;
    int height;
} WindowSize;

static WindowSize read_window_size(void)
{
    WindowSize size = { 1280, 800 };
    char path[PATH_LEN];
    int width, height;
    FILE *f;
    snprintf(path, sizeof(path), "%s\\image\\data\\screen.txt", root);
    f = fopen(path, "rb");
    if (!f)
        return size;
    if (fscanf(f, "%d %d", &width, &height) == 2 && width >= 320 && width <= 8192 && height >= 320 && height <= 8192) {
        size.width = width;
        size.height = height;
    }
    fclose(f);
    return size;
}

static void set_env_number(const char *itemName, int number)
{
    char value[16];
    snprintf(value, sizeof(value), "%d", number);
    SetEnvironmentVariableA(itemName, value);
}

static void apply_screen(void)
{
    WindowSize size = read_window_size();
    int half_width = GetSystemMetrics(SM_CXVIRTUALSCREEN) / 2;
    int half_height = GetSystemMetrics(SM_CYVIRTUALSCREEN) / 2;
    set_env_number("WINDOW_WIDTH", size.width);
    set_env_number("WINDOW_HEIGHT", size.height);
    set_env_number("SCREEN_WIDTH", size.width > half_width ? size.width : half_width);
    set_env_number("SCREEN_HEIGHT", size.height > half_height ? size.height : half_height);
    set_env_number("SCREEN_DPI", SCREEN_DENSITY);
}

static void show_error(const char *textStr)
{
    MessageBoxA(NULL, textStr, "Android", MB_ICONERROR | MB_OK);
}

static void ensure_dir(const char *relative)
{
    char fullBuf[PATH_LEN];
    char *p;
    file_path(fullBuf, root, relative);
    for (p = fullBuf + strlen(root) + 1; *p; p++) {
        if (*p == '\\') {
            *p = 0;
            CreateDirectoryA(fullBuf, NULL);
            *p = '\\';
        }
    }
    CreateDirectoryA(fullBuf, NULL);
}

static int copy_tree(const char *srcRef, const char *dest)
{
    char lookup[PATH_LEN], k[PATH_LEN], h[PATH_LEN];
    WIN32_FIND_DATAA info;
    HANDLE find_obj;
    int isOk = 1;
    CreateDirectoryA(dest, NULL);
    file_path(lookup, srcRef, "*");
    find_obj = FindFirstFileA(lookup, &info);
    if (find_obj == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (!strcmp(info.cFileName, ".") || !strcmp(info.cFileName, ".."))
            continue;
        file_path(k, srcRef, info.cFileName);
        file_path(h, dest, info.cFileName);
        if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            isOk = copy_tree(k, h) && isOk;
        else if (!file_exists(h))
            isOk = CopyFileA(k, h, TRUE) && isOk;
    } while (FindNextFileA(find_obj, &info));
    FindClose(find_obj);
    return isOk;
}

static void init_urandom(void)
{
    char file_ops[PATH_LEN];
    unsigned char payload[4096];
    DWORD written = 0;
    HANDLE h;
    file_path(file_ops, root, "image\\dev\\urandom");
    if (file_exists(file_ops) || !RtlGenRandom(payload, sizeof(payload)))
        return;
    h = CreateFileA(file_ops, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    WriteFile(h, payload, sizeof(payload), &written, NULL);
    CloseHandle(h);
}

static int read_bios(const char *itemName, char *val, DWORD span)
{
    return RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS", itemName, RRF_RT_REG_SZ, NULL,
                        val, &span) == ERROR_SUCCESS && val[0];
}

static void build_number(const char *model_number, char *text, size_t size)
{
    char path[PATH_LEN], owner[64] = "";
    FILE *f;
    file_path(path, root, "build_owner.txt");
    f = fopen(path, "rb");
    if (f) {
        if (!fgets(owner, sizeof(owner), f))
            owner[0] = 0;
        fclose(f);
    }
    owner[strcspn(owner, "\r\n")] = 0;
    snprintf(text, size, "%s%s%s", owner, owner[0] ? "@" : "", model_number);
}

static int stock_property(const char *key, char *value, size_t size)
{
    char path[PATH_LEN], line[256];
    size_t length = strlen(key);
    int found = 0;
    FILE *f;
    file_path(path, root, "image\\system\\build.prop");
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (!found && fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, length) || line[length] != '=')
            continue;
        line[strcspn(line, "\r\n")] = 0;
        snprintf(value, size, "%s", line + length + 1);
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

static void write_build_number(FILE *f, const char *product, const char *number)
{
    char stock[32];
    const char *at = strchr(number, '@');
    fprintf(f, "ro.build.display.id=%s\n", number);
    fprintf(f, "gsm.version.baseband=%s\n", number);
    if (at)
        fprintf(f, "ro.build.user=%.*s\nro.build.host=%s\n", (int) (at - number), number, product);
    SetEnvironmentVariableA("ANDROIDPORT_BUILD", number);
    if (!stock_property("ro.build.version.incremental", stock, sizeof(stock)) || !stock[0])
        return;
    fprintf(f, "ro.androidport.stock=%s\nro.build.version.incremental=%s\n", stock, number);
    write_stamped(f, "ro.build.description", stock, number);
    write_stamped(f, "ro.build.fingerprint", stock, number);
}

static void write_hardware(void)
{
    char file_ops[PATH_LEN];
    char manufacturer[64], product[64], familyName[64], model[92], number[92];
    FILE *f;
    file_path(file_ops, root, "image\\data\\hardware.prop");
    f = fopen(file_ops, "wb");
    if (!f)
        return;
    fprintf(f, "ro.sf.lcd_density=%d\nro.build.characteristics=tablet\n", SCREEN_DENSITY);
    if (read_bios("SystemProductName", product, sizeof(product))) {
        if (!read_bios("SystemManufacturer", manufacturer, sizeof(manufacturer)))
            manufacturer[0] = 0;
        if (!read_bios("SystemFamily", familyName, sizeof(familyName)) || !strcmp(familyName, product))
            familyName[0] = 0;
        snprintf(model, sizeof(model), "%.60s%s%.28s", familyName, familyName[0] ? " " : "", product);
        build_number(product, number, sizeof(number));
        fprintf(f, "ro.product.model=%s\n", model);
        write_build_number(f, product, number);
        if (manufacturer[0])
            fprintf(f, "ro.product.manufacturer=%s\n", manufacturer);
    }
    fclose(f);
}

static void write_build_prop(void)
{
    char file_ops[PATH_LEN], buildOut[16], dateBuf[64], number[92];
    DWORD span = sizeof(buildOut);
    time_t currentTime = time(NULL);
    FILE *f;
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "CurrentBuildNumber",
                     RRF_RT_REG_SZ, NULL, buildOut, &span) != ERROR_SUCCESS)
        return;
    strftime(dateBuf, sizeof(dateBuf), "%a %b %d %H:%M:%S %Y", localtime(&currentTime));
    file_path(file_ops, root, "image\\proc\\version");
    f = fopen(file_ops, "wb");
    if (!f)
        return;
    fprintf(f, "Linux version Windows-NT-10.0.%s (%s) (gcc version %s ) #1 %s\n", buildOut,
            GetEnvironmentVariableA("ANDROIDPORT_BUILD", number, sizeof(number)) ? number : "AndroidPort", __VERSION__, dateBuf);
    fclose(f);
}

static void set_env_default(const char *itemName, const char *fallback)
{
    char val[2];
    if (!GetEnvironmentVariableA(itemName, val, sizeof(val)) && GetLastError() == ERROR_ENVVAR_NOT_FOUND)
        SetEnvironmentVariableA(itemName, fallback);
}

static void setup_environment(void)
{
    static const char *const classes[] = {
        "core", "conscrypt", "okhttp", "core-junit", "bouncycastle", "ext", "framework", "framework2",
        "telephony-common", "voip-common", "mms-common", "android.policy", "services", "apache-xml", "webviewchromium"
    };
    static const struct { const char *itemName; const char *val; } statics[] = {
        { "ANDROID_ROOT", "/system" }, { "ANDROID_DATA", "/data" }, { "CLASSPATH", "" },
        { "LD_LIBRARY_PATH", "/system/lib" }, { "EXTERNAL_STORAGE", "/storage/sdcard" },
        { "ANDROID_STORAGE", "/storage" }, { "ANDROID_ASSETS", "/system/app" }, { "ASEC_MOUNTPOINT", "/mnt/asec" },
        { "LOOP_MOUNTPOINT", "/mnt/obb" }
    };
    static char paths[32768];
    static char bootClasspath[4096];
    static char prevVal[24576];
    char image[PATH_LEN];
    unsigned int i;
    size_t n = 0;
    for (i = 0; i < sizeof(statics) / sizeof(statics[0]); i++)
        SetEnvironmentVariableA(statics[i].itemName, statics[i].val);
    set_env_default("ANDROID_LOG_TAGS", "*:i");
    set_env_default("SURFACE_HIDDEN", "0");
    for (i = 0; i < sizeof(classes) / sizeof(classes[0]); i++)
        n += (size_t) snprintf(bootClasspath + n, sizeof(bootClasspath) - n, "%s/system/framework/%s.jar", i ? ":" : "", classes[i]);
    SetEnvironmentVariableA("BOOTCLASSPATH", bootClasspath);
    file_path(image, root, "image");
    SetEnvironmentVariableA("COMPAT_ROOT", image);
    if (!GetEnvironmentVariableA("PATH", prevVal, sizeof(prevVal)))
        prevVal[0] = 0;
    snprintf(paths, sizeof(paths), "%s;%s", run, prevVal);
    SetEnvironmentVariableA("PATH", paths);
}

static HANDLE record_file(const char *itemName, const char *kind)
{
    char file_ops[PATH_LEN], prevVal[PATH_LEN];
    SECURITY_ATTRIBUTES inheritAttrs = { sizeof(inheritAttrs), NULL, TRUE };
    snprintf(file_ops, sizeof(file_ops), "%s\\%s.%s.txt", logs, itemName, kind);
    snprintf(prevVal, sizeof(prevVal), "%s\\%s.%s.prev.txt", logs, itemName, kind);
    MoveFileExA(file_ops, prevVal, MOVEFILE_REPLACE_EXISTING);
    return CreateFileA(file_ops, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritAttrs, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
}

static HANDLE start_process(const char *itemName, const char *program, const char *argList)
{
    char run_command[4096];
    char fullBuf[PATH_LEN];
    STARTUPINFOA startMark;
    PROCESS_INFORMATION process;
    BOOL isOk;
    const char *ident = strcmp(itemName, "sysproc") ? NULL : "1000";
    SetEnvironmentVariableA("COMPAT_UID", ident);
    SetEnvironmentVariableA("COMPAT_GID", ident);
    file_path(fullBuf, run, program);
    snprintf(run_command, sizeof(run_command), "\"%s\"%s%s", fullBuf, argList ? " " : "", argList ? argList : "");
    memset(&startMark, 0, sizeof(startMark));
    startMark.cb = sizeof(startMark);
    startMark.dwFlags = STARTF_USESTDHANDLES;
    startMark.hStdOutput = record_file(itemName, "waveOut");
    startMark.hStdError = record_file(itemName, "err");
    isOk = CreateProcessA(fullBuf, run_command, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, root, &startMark, &process);
    CloseHandle(startMark.hStdOutput);
    CloseHandle(startMark.hStdError);
    if (!isOk)
        return NULL;
    AssignProcessToJobObject(job_object, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    return process.hProcess;
}

static HANDLE create_job_object(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limitInfo;
    HANDLE work = CreateJobObjectA(NULL, NULL);
    if (!work)
        return NULL;
    memset(&limitInfo, 0, sizeof(limitInfo));
    limitInfo.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(work, JobObjectExtendedLimitInformation, &limitInfo, sizeof(limitInfo));
    return work;
}

static int apk_path(wchar_t *file_path, DWORD span)
{
    int itemCount = 0;
    wchar_t **argStr = CommandLineToArgvW(GetCommandLineW(), &itemCount);
    int found = 0;
    if (argStr && itemCount > 1) {
        DWORD n = GetFullPathNameW(argStr[1], span, file_path, NULL);
        found = n > 4 && n < span && !_wcsicmp(file_path + n - 4, L".apk");
    }
    LocalFree(argStr);
    return found;
}

static void log_exit(const char *itemName, HANDLE process)
{
    char file_ops[PATH_LEN];
    DWORD kod = 0;
    SYSTEMTIME an;
    FILE *f;
    GetExitCodeProcess(process, &kod);
    GetLocalTime(&an);
    file_path(file_ops, logs, "start.txt");
    f = fopen(file_ops, "ab");
    if (!f)
        return;
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d %s exit=0x%08lx\n", an.wYear, an.wMonth, an.wDay, an.wHour, an.wMinute,
            an.wSecond, itemName, kod);
    fclose(f);
}

static void stop_job(HANDLE job)
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
    int i;
    TerminateJobObject(job, 0);
    for (i = 0; i < 200; i++) {
        if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), NULL)
            || !info.ActiveProcesses)
            break;
        Sleep(50);
    }
    CloseHandle(job);
}

static int remove_contents(const wchar_t *folder, int keep_host_settings)
{
    wchar_t pattern[WIDE_PATH], child[WIDE_PATH];
    WIN32_FIND_DATAW info;
    HANDLE search;
    int ok = 1;
    _snwprintf(pattern, WIDE_PATH, L"%ls\\*", folder);
    pattern[WIDE_PATH - 1] = 0;
    search = FindFirstFileW(pattern, &info);
    if (search == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
    do {
        if (!wcscmp(info.cFileName, L".") || !wcscmp(info.cFileName, L".."))
            continue;
        if (keep_host_settings && (!_wcsicmp(info.cFileName, L"screen.txt") || !_wcsicmp(info.cFileName, L"modem.conf")))
            continue;
        _snwprintf(child, WIDE_PATH, L"%ls\\%ls", folder, info.cFileName);
        child[WIDE_PATH - 1] = 0;
        if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                ok = remove_contents(child, 0) && ok;
            SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
            ok = RemoveDirectoryW(child) && ok;
        } else {
            SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
            ok = DeleteFileW(child) && ok;
        }
    } while (FindNextFileW(search, &info));
    FindClose(search);
    return ok;
}

static int empty_folder(const char *relative, int keep_host_settings)
{
    char full[PATH_LEN];
    wchar_t plain[PATH_LEN], wide[WIDE_PATH];
    int attempt;
    file_path(full, root, relative);
    if (!MultiByteToWideChar(CP_ACP, 0, full, -1, plain, PATH_LEN))
        return 0;
    _snwprintf(wide, WIDE_PATH, L"\\\\?\\%ls", plain);
    wide[WIDE_PATH - 1] = 0;
    for (attempt = 0; attempt < 6; attempt++) {
        if (remove_contents(wide, keep_host_settings))
            return 1;
        Sleep(500);
    }
    return 0;
}

static int wipe_requested(void)
{
    char path[PATH_LEN], line[256];
    int wanted = 0;
    FILE *f;
    file_path(path, root, "image\\cache\\recovery\\command");
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (!wanted && fgets(line, sizeof(line), f))
        wanted = !strncmp(line, "--wipe_data", 11);
    fclose(f);
    DeleteFileA(path);
    return wanted;
}

static void factory_reset(void)
{
    int ok = empty_folder("image\\data", 1);
    ok = empty_folder("image\\cache", 0) && ok;
    if (!ok)
        show_error("Factory reset could not remove every file. Close other programs that use the image folder and reset again.");
}

static int run_android(void)
{
    static const char *const services_list[] = { "servicemanager", "installd", "zygote" };
    HANDLE wait_for_log[5];
    DWORD retVal;
    unsigned int i;
    char program[64], command[PATH_LEN];
    file_path(command, root, "image\\cache\\recovery\\command");
    DeleteFileA(command);
    for (i = 0; i < 3; i++) {
        ResetEvent(power_events[i]);
        wait_for_log[2 + i] = power_events[i];
    }
    if (!start_process("binderd", "binderd.exe", NULL))
        return 1;
    for (i = 0; i < 200 && !WaitNamedPipeA(CB_PIPE_NAME, 50); i++)
        Sleep(50);
    for (i = 0; i < sizeof(services_list) / sizeof(services_list[0]); i++) {
        snprintf(program, sizeof(program), "%s.exe", services_list[i]);
        if (!start_process(services_list[i], program, NULL))
            return 1;
    }
    start_process("adbd", "adbd.exe", NULL);
    start_process("modemd", "modemd.exe", NULL);
    wait_for_log[0] = start_process("surfaced", "surfaced.exe", NULL);
    Sleep(700);
    wait_for_log[1] = start_process("sysproc", "app_process.exe", "-Xrs -Xint:fast /system/bin com.android.server.SystemServer");
    if (!wait_for_log[0] || !wait_for_log[1])
        return 1;
    retVal = WaitForMultipleObjects(5, wait_for_log, FALSE, INFINITE);
    if (retVal == WAIT_OBJECT_0 || retVal == WAIT_OBJECT_0 + 1)
        log_exit(retVal == WAIT_OBJECT_0 ? "surfaced" : "sysproc", wait_for_log[retVal - WAIT_OBJECT_0]);
    CloseHandle(wait_for_log[0]);
    CloseHandle(wait_for_log[1]);
    if (retVal == WAIT_OBJECT_0 + 2)
        return RESULT_SHUTDOWN;
    if (retVal == WAIT_OBJECT_0 + 3)
        return RESULT_REBOOT;
    if (retVal == WAIT_OBJECT_0 + 4)
        return RESULT_RECOVERY;
    return retVal == WAIT_OBJECT_0 ? 0 : RESULT_CRASHED;
}

static int prepare_data(void)
{
    static const char *const dirs[] = {
        "output\\logs", "image\\dev", "image\\sys\\class\\net", "image\\data\\dalvik-cache", "image\\data\\system", "image\\data\\data", "image\\data\\app",
        "image\\data\\misc", "image\\data\\app-lib", "image\\data\\app-private", "image\\data\\app-asec",
        "image\\data\\drm", "image\\data\\media", "image\\data\\resource-cache",
        "image\\data\\local\\tmp", "image\\storage\\sdcard", "image\\cache", "image\\cache\\recovery", "image\\proc",
        "image\\mnt\\asec", "image\\mnt\\obb"
    };
    char srcRef[PATH_LEN], dest[PATH_LEN];
    unsigned int i;
    for (i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        ensure_dir(dirs[i]);
    init_urandom();
    file_path(srcRef, root, "image\\factory");
    file_path(dest, root, "image\\data\\local.prop");
    if (file_exists(dest))
        return 1;
    file_path(dest, root, "image\\data");
    return copy_tree(srcRef, dest);
}

static int send_modem(const char *text)
{
    HANDLE pipeHandle = INVALID_HANDLE_VALUE;
    DWORD written = 0;
    int attempt, sent;
    for (attempt = 0; attempt < 5; attempt++) {
        pipeHandle = CreateFileA(MODEM_PIPE, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (pipeHandle != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY)
            break;
        WaitNamedPipeA(MODEM_PIPE, 1000);
    }
    if (pipeHandle == INVALID_HANDLE_VALUE)
        return 0;
    sent = WriteFile(pipeHandle, text, (DWORD) strlen(text), &written, NULL) && written == strlen(text);
    if (sent)
        FlushFileBuffers(pipeHandle);
    CloseHandle(pipeHandle);
    return sent;
}

static int settings_command(void)
{
    char path[MAX_PATH], command[MAX_PATH + 4];
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    char *slash;
    int itemCount = 0;
    wchar_t **argStr = CommandLineToArgvW(GetCommandLineW(), &itemCount);
    int wanted = argStr && itemCount > 1 && !_wcsicmp(argStr[1], L"--settings");
    LocalFree(argStr);
    if (!wanted)
        return 0;
    if (!GetModuleFileNameA(NULL, path, MAX_PATH))
        return 1;
    slash = strrchr(path, '\\');
    if (!slash || slash - path + 32 > MAX_PATH)
        return 1;
    strcpy(slash + 1, "output\\run\\settings.exe");
    snprintf(command, sizeof(command), "\"%s\"", path);
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    if (CreateProcessA(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    return 1;
}

static int phone_command(void)
{
    int itemCount = 0, handled = 0;
    wchar_t **argStr = CommandLineToArgvW(GetCommandLineW(), &itemCount);
    wchar_t wide[128] = L"";
    char text[256];
    if (argStr && itemCount > 2 && !_wcsicmp(argStr[1], L"--call")) {
        wchar_t number[64];
        const wchar_t *from = argStr[2];
        int used = 0;
        for (; *from && used < 63; from++) {
            if (wcschr(L"0123456789+*#", *from))
                number[used++] = *from;
        }
        number[used] = 0;
        _snwprintf(wide, 126, L"call %ls%ls%ls\n", number, itemCount > 3 ? L" " : L"", itemCount > 3 ? argStr[3] : L"");
        handled = 1;
    } else if (argStr && itemCount > 1 && !_wcsicmp(argStr[1], L"--hangup")) {
        wcscpy(wide, L"hangup\n");
        handled = 1;
    }
    LocalFree(argStr);
    if (!handled)
        return 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, sizeof(text), NULL, NULL) || !send_modem(text))
        show_error("Android is not running. Start Android.exe first, then try again.");
    return 1;
}

int WINAPI WinMain(HINSTANCE sample, HINSTANCE prev, LPSTR run_command, int showCmd)
{
    char srcRef[PATH_LEN], dest[PATH_LEN];
    char *endPos;
    HANDLE singleton;
    wchar_t apk[MAX_PATH];
    int has_apk;
    int retVal, test;
    (void) sample;
    (void) prev;
    (void) run_command;
    (void) showCmd;

    SetProcessDPIAware();
    if (settings_command() || phone_command())
        return 0;
    has_apk = apk_path(apk, MAX_PATH);
    singleton = CreateMutexA(NULL, FALSE, "Local\\AndroidPort.singleton");
    if (singleton && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND window = FindWindowA("CompatSurface", NULL);
        if (window) {
            ShowWindow(window, SW_RESTORE);
            SetForegroundWindow(window);
            if (has_apk) {
                COPYDATASTRUCT payload;
                payload.dwData = INSTALL_MSG;
                payload.cbData = (DWORD) ((wcslen(apk) + 1) * sizeof(wchar_t));
                payload.lpData = apk;
                SendMessageA(window, WM_COPYDATA, 0, (LPARAM) &payload);
            }
        }
        return 0;
    }
    if (!GetModuleFileNameA(NULL, root, sizeof(root)) || (endPos = strrchr(root, '\\')) == NULL)
        return 1;
    *endPos = 0;
    file_path(run, root, "output\\run");
    if (GetEnvironmentVariableA("ANDROID_RUN", dest, sizeof(dest)))
        snprintf(run, sizeof(run), "%s", dest);
    file_path(logs, root, "output\\logs");
    file_path(dest, run, "app_process.exe");
    file_path(srcRef, root, "image\\system\\framework\\framework.jar");
    if (!file_exists(dest) || !file_exists(srcRef)) {
        show_error("Android files were not found. Android.exe must be in the project folder, next to the output and image folders.");
        return 1;
    }
    setup_environment();
    SetEnvironmentVariableW(L"ANDROID_INSTALL", has_apk ? apk : NULL);

    power_events[0] = CreateEventA(NULL, TRUE, FALSE, "Local\\AndroidPort.shutdown");
    power_events[1] = CreateEventA(NULL, TRUE, FALSE, "Local\\AndroidPort.reboot");
    power_events[2] = CreateEventA(NULL, TRUE, FALSE, "Local\\AndroidPort.recovery");
    if (!power_events[0] || !power_events[1] || !power_events[2])
        return 1;
    test = 0;
    for (;;) {
        if (!prepare_data()) {
            show_error("Failed to prepare first-boot data (image\\factory).");
            return 1;
        }
        apply_screen();
        write_hardware();
        write_build_prop();
        job_object = create_job_object();
        if (!job_object)
            return 1;
        retVal = run_android();
        stop_job(job_object);
        SetEnvironmentVariableW(L"ANDROID_INSTALL", NULL);
        if (retVal == RESULT_REBOOT || retVal == RESULT_RECOVERY) {
            if (retVal == RESULT_RECOVERY && wipe_requested())
                factory_reset();
            test = 0;
        } else if (retVal != RESULT_CRASHED || test++ >= RESTART_LIMIT) {
            break;
        }
        Sleep(1500);
    }
    if (retVal == RESULT_SHUTDOWN)
        retVal = 0;
    if (retVal)
        show_error("Android failed to start. Details are in the output\\logs folder.");
    return retVal;
}
