#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "setup.h"

#define OUTPUT_SIZE 8192
#define TEST_LIMIT 90

typedef struct WorkItem {
    wchar_t file_path[MAX_PATH];
    HWND window;
} WorkItem;

static SRWLOCK orderIndex = SRWLOCK_INIT;
static volatile LONG counter;

static int run_pm(const char *dest, char *output, DWORD span)
{
    wchar_t program[MAX_PATH];
    wchar_t run_command[1024];
    wchar_t *endPos;
    SECURITY_ATTRIBUTES inheritAttrs = { sizeof(inheritAttrs), NULL, TRUE };
    STARTUPINFOW startMark;
    PROCESS_INFORMATION process;
    HANDLE readIn, writeOut;
    DWORD total = 0, bytesRead = 0;
    if (!GetModuleFileNameW(NULL, program, MAX_PATH) || (endPos = wcsrchr(program, L'\\')) == NULL)
        return -1;
    wcscpy(endPos + 1, L"app_process.exe");
    _snwprintf(run_command, 1023, L"\"%ls\" -Xrs -Xint:portable /system/bin com.android.commands.pm.Pm install -r %hs",
               program, dest);
    run_command[1023] = 0;
    if (!CreatePipe(&readIn, &writeOut, &inheritAttrs, 0))
        return -1;
    SetHandleInformation(readIn, HANDLE_FLAG_INHERIT, 0);
    memset(&startMark, 0, sizeof(startMark));
    startMark.cb = sizeof(startMark);
    startMark.dwFlags = STARTF_USESTDHANDLES;
    startMark.hStdOutput = writeOut;
    startMark.hStdError = writeOut;
    SetEnvironmentVariableW(L"CLASSPATH", L"/system/framework/pm.jar");
    if (!CreateProcessW(program, run_command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &startMark, &process)) {
        CloseHandle(readIn);
        CloseHandle(writeOut);
        return -1;
    }
    CloseHandle(writeOut);
    while (total + 1 < span && ReadFile(readIn, output + total, span - 1 - total, &bytesRead, NULL) && bytesRead)
        total += bytesRead;
    output[total] = 0;
    CloseHandle(readIn);
    if (WaitForSingleObject(process.hProcess, 180000) != WAIT_OBJECT_0)
        TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

static const wchar_t *explain(const char *output)
{
    static const struct { const char *code; const wchar_t *text; } reasons[] = {
        { "INSTALL_FAILED_OLDER_SDK", L"This app needs a newer Android version than 4.4." },
        { "INSTALL_PARSE_FAILED_NO_CERTIFICATES",
          L"Android 4.4 cannot read the signature of this app. It is probably made for a newer Android version." },
        { "INSTALL_PARSE_FAILED", L"The file is damaged or is not an app that Android 4.4 understands." },
        { "INSTALL_FAILED_INVALID_APK", L"The file is not a valid app." },
        { "INSTALL_FAILED_INSUFFICIENT_STORAGE", L"There is not enough free space." },
        { "INSTALL_FAILED_UPDATE_INCOMPATIBLE",
          L"This app is already installed with a different signature. Uninstall it first." },
        { "INSTALL_FAILED_VERSION_DOWNGRADE", L"A newer version of this app is already installed." },
        { "INSTALL_FAILED_MISSING_SHARED_LIBRARY", L"This app needs a library this system does not have." }
    };
    unsigned int i;
    for (i = 0; i < sizeof(reasons) / sizeof(reasons[0]); i++) {
        if (strstr(output, reasons[i].code))
            return reasons[i].text;
    }
    return L"Android could not install it.";
}

static DWORD WINAPI install_thread(LPVOID payload)
{
    WorkItem *work = (WorkItem *) payload;
    static char output[OUTPUT_SIZE];
    wchar_t copyBuf[MAX_PATH * 2];
    wchar_t msg[1024];
    wchar_t *root = _wgetenv(L"COMPAT_ROOT");
    const wchar_t *itemName = wcsrchr(work->file_path, L'\\');
    char dest[64];
    const char *err;
    LONG no = InterlockedIncrement(&counter);
    int i, isOk = 0;
    itemName = itemName ? itemName + 1 : work->file_path;
    AcquireSRWLockExclusive(&orderIndex);
    output[0] = 0;
    if (root) {
        snprintf(dest, sizeof(dest), "/data/local/tmp/install_%ld.apk", no);
        _snwprintf(copyBuf, MAX_PATH * 2 - 1, L"%ls\\data\\local\\tmp\\install_%ld.apk", root, no);
        copyBuf[MAX_PATH * 2 - 1] = 0;
        if (CopyFileW(work->file_path, copyBuf, FALSE)) {
            for (i = 0; i < TEST_LIMIT; i++) {
                if (run_pm(dest, output, sizeof(output)))
                    break;
                if (strstr(output, "Success") || strstr(output, "Failure"))
                    break;
                Sleep(2000);
            }
            isOk = strstr(output, "Success") != NULL;
            DeleteFileW(copyBuf);
        }
    }
    if (isOk) {
        _snwprintf(msg, 1023, L"Installed %ls. You can find it in the app list.", itemName);
    } else {
        err = strstr(output, "Failure");
        _snwprintf(msg, 1023, L"Failed to install %ls.\n\n%ls\n\n%.200hs", itemName,
                   err ? explain(err) : L"Could not reach the package manager.", err ? err : "");
    }
    msg[1023] = 0;
    ReleaseSRWLockExclusive(&orderIndex);
    MessageBoxW(work->window, msg, L"Android", MB_OK | (isOk ? MB_ICONINFORMATION : MB_ICONWARNING));
    free(work);
    return 0;
}

void start_install(HWND window, const wchar_t *file_path)
{
    size_t span = wcslen(file_path);
    WorkItem *work;
    HANDLE thread;
    if (span < 5 || span >= MAX_PATH || _wcsicmp(file_path + span - 4, L".apk"))
        return;
    work = (WorkItem *) calloc(1, sizeof(*work));
    if (!work)
        return;
    wcscpy(work->file_path, file_path);
    work->window = window;
    thread = CreateThread(NULL, 0, install_thread, work, 0, NULL);
    if (thread)
        CloseHandle(thread);
    else
        free(work);
}
