#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CMD_BUF_SIZE 8192

static HANDLE job_object;

int __android_log_print(int priority, const char *labelChar, const char *fmt, ...);

typedef struct ChildProc {
    HANDLE process;
    DWORD pid;
    char itemName[128];
} ChildProc;

static DWORD WINAPI wait_child(LPVOID payload)
{
    ChildProc *c = (ChildProc *) payload;
    DWORD kod = 0;
    WaitForSingleObject(c->process, INFINITE);
    GetExitCodeProcess(c->process, &kod);
    __android_log_print(4, "Zygote", "Process %lu (%s) exited with code 0x%lx", c->pid, c->itemName, kod);
    CloseHandle(c->process);
    free(c);
    return 0;
}

static void watch_child(HANDLE process, DWORD pid, const char *const *argList, int itemCount)
{
    ChildProc *c = (ChildProc *) calloc(1, sizeof(*c));
    HANDLE thread;
    int i;
    if (!c) {
        CloseHandle(process);
        return;
    }
    c->process = process;
    c->pid = pid;
    for (i = 0; i < itemCount; i++) {
        if (!strncmp(argList[i], "--nice-name=", 12))
            strncpy(c->itemName, argList[i] + 12, sizeof(c->itemName) - 1);
    }
    thread = CreateThread(NULL, 0, wait_child, c, 0, NULL);
    if (thread)
        CloseHandle(thread);
}

int init_process(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limitInfo;
    job_object = CreateJobObjectA(NULL, NULL);
    if (!job_object)
        return -1;
    memset(&limitInfo, 0, sizeof(limitInfo));
    limitInfo.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    return SetInformationJobObject(job_object, JobObjectExtendedLimitInformation, &limitInfo, sizeof(limitInfo)) ? 0 : -1;
}

static int append_buf(char *run_command, const char *argStr)
{
    size_t span = strlen(run_command);
    if (strchr(argStr, '"') || strchr(argStr, '\\') || span + strlen(argStr) + 4 >= CMD_BUF_SIZE)
        return -1;
    snprintf(run_command + span, CMD_BUF_SIZE - span, "%s\"%s\"", span ? " " : "", argStr);
    return 0;
}

int spawn_process(const char *const *argList, int itemCount, const char *uid, const char *gid)
{
    char program[MAX_PATH];
    char run_command[CMD_BUF_SIZE];
    char *endPos;
    STARTUPINFOA startMark;
    PROCESS_INFORMATION process;
    int i;
    if (!GetModuleFileNameA(NULL, program, sizeof(program)))
        return -1;
    endPos = strrchr(program, '\\');
    if (!endPos || (size_t) (endPos - program) + sizeof("\\app_process.exe") >= sizeof(program))
        return -1;
    strcpy(endPos, "\\app_process.exe");
    run_command[0] = 0;
    if (append_buf(run_command, "app_process"))
        return -1;
    for (i = 0; i < itemCount; i++) {
        if (append_buf(run_command, argList[i]))
            return -1;
    }
    SetEnvironmentVariableA("COMPAT_UID", uid);
    SetEnvironmentVariableA("COMPAT_GID", gid);
    memset(&startMark, 0, sizeof(startMark));
    startMark.cb = sizeof(startMark);
    startMark.dwFlags = STARTF_USESTDHANDLES;
    startMark.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startMark.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startMark.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessA(program, run_command, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &startMark, &process))
        return -1;
    if (job_object)
        AssignProcessToJobObject(job_object, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    watch_child(process.hProcess, process.dwProcessId, argList, itemCount);
    return (int) process.dwProcessId;
}
