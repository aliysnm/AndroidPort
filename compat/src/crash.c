#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>

int __android_log_write(int priority, const char *labelChar, const char *textStr);

#define LOG_FATAL 7
#define MAX_DEPTH 24

static volatile LONG reported;
static volatile DWORD reporting_tid;

static void format_addr(char *buf, size_t span, void *addr)
{
    HMODULE grallocMod = NULL;
    char file_path[MAX_PATH];
    const char *itemName = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR) addr, &grallocMod) && GetModuleFileNameA(grallocMod, file_path, sizeof(file_path))) {
        const char *endPos = strrchr(file_path, '\\');
        itemName = endPos ? endPos + 1 : file_path;
    }
    snprintf(buf, span, "%s+0x%lx", itemName, (unsigned long) ((char *) addr - (char *) grallocMod));
}

static int is_call_return(const unsigned char *addr)
{
    MEMORY_BASIC_INFORMATION region;
    if (!VirtualQuery(addr, &region, sizeof(region)) || region.State != MEM_COMMIT || region.Type != MEM_IMAGE
        || !(region.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
        || (const unsigned char *) addr - (const unsigned char *) region.BaseAddress < 8)
        return 0;
    return addr[-5] == 0xe8 || (addr[-2] == 0xff && (addr[-1] & 0x38) == 0x10)
        || (addr[-3] == 0xff && (addr[-2] & 0x38) == 0x10) || (addr[-6] == 0xff && (addr[-5] & 0x38) == 0x10);
}

static int collect_stack(const CONTEXT *ctx, const void **addrs)
{
    const DWORD *pos = (const DWORD *) (ULONG_PTR) ctx->Esp;
    MEMORY_BASIC_INFORMATION region;
    const DWORD *endPos;
    int foundCount = 0;
    if (!VirtualQuery(pos, &region, sizeof(region)))
        return 0;
    endPos = (const DWORD *) ((const char *) region.BaseAddress + region.RegionSize);
    for (; pos < endPos && foundCount < MAX_DEPTH; pos++) {
        const unsigned char *candidate = (const unsigned char *) (ULONG_PTR) *pos;
        if (is_call_return(candidate))
            addrs[foundCount++] = candidate;
    }
    return foundCount;
}

static void dump_stack(const void **addrs, int itemCount)
{
    char line[360];
    char loc[300];
    int i;
    for (i = 0; i < itemCount; i++) {
        format_addr(loc, sizeof(loc), (void *) addrs[i]);
        snprintf(line, sizeof(line), "  #%02d %s", i + 1, loc);
        __android_log_write(LOG_FATAL, "libc", line);
    }
}

static void scan_stack(const CONTEXT *ctx)
{
    const void *addrs[MAX_DEPTH];
    dump_stack(addrs, collect_stack(ctx, addrs));
}

static void dump_other_threads(void)
{
    const void *addrs[MAX_DEPTH];
    char line[360];
    char loc[300];
    THREADENTRY32 input;
    HANDLE itemList = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (itemList == INVALID_HANDLE_VALUE)
        return;
    input.dwSize = sizeof(input);
    if (Thread32First(itemList, &input)) {
        do {
            HANDLE thread;
            CONTEXT ctx;
            int itemCount = 0;
            const void *curAddr = NULL;
            if (input.th32OwnerProcessID != GetCurrentProcessId() || input.th32ThreadID == GetCurrentThreadId())
                continue;
            thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, input.th32ThreadID);
            if (!thread)
                continue;
            if (SuspendThread(thread) != (DWORD) -1) {
                ctx.ContextFlags = CONTEXT_CONTROL;
                if (GetThreadContext(thread, &ctx)) {
                    curAddr = (const void *) (ULONG_PTR) ctx.Eip;
                    itemCount = collect_stack(&ctx, addrs);
                }
                ResumeThread(thread);
            }
            CloseHandle(thread);
            format_addr(loc, sizeof(loc), (void *) curAddr);
            snprintf(line, sizeof(line), "--- thread %lu at %s", input.th32ThreadID, loc);
            __android_log_write(LOG_FATAL, "libc", line);
            dump_stack(addrs, itemCount);
        } while (Thread32Next(itemList, &input));
    }
    CloseHandle(itemList);
}

typedef long (__cdecl *GetVMsFn)(void **, int, int *);

static void dump_vm(const CONTEXT *c)
{
    char line[360];
    void *jvm = NULL;
    int itemCount = 0;
    const DWORD *obj = (const DWORD *) (ULONG_PTR) c->Esi;
    MEMORY_BASIC_INFORMATION region;
    HMODULE dvm = GetModuleHandleA("libdvm.dll");
    GetVMsFn query_vms = dvm ? (GetVMsFn) (void *) GetProcAddress(dvm, "JNI_GetCreatedJavaVMs") : NULL;
    if (query_vms)
        query_vms(&jvm, 1, &itemCount);
    snprintf(line, sizeof(line), "    created VM %p (count %d)", jvm, itemCount);
    __android_log_write(LOG_FATAL, "libc", line);
    if (VirtualQuery(obj, &region, sizeof(region)) && region.State == MEM_COMMIT && !(region.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        && (const char *) (obj + 6) <= (const char *) region.BaseAddress + region.RegionSize) {
        snprintf(line, sizeof(line), "    object at esi: %08lx %08lx %08lx %08lx %08lx %08lx", obj[0], obj[1], obj[2],
                 obj[3], obj[4], obj[5]);
        __android_log_write(LOG_FATAL, "libc", line);
    }
}

static void dump_registers(const CONTEXT *c)
{
    char line[360];
    char loc[300];
    const DWORD *memory = (const DWORD *) (ULONG_PTR) c->Eax;
    MEMORY_BASIC_INFORMATION region;
    snprintf(line, sizeof(line), "    eax %08lx  ebx %08lx  ecx %08lx  edx %08lx  esi %08lx  edi %08lx  ebp %08lx  esp %08lx",
             c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    __android_log_write(LOG_FATAL, "libc", line);
    if (VirtualQuery(memory, &region, sizeof(region)) && region.State == MEM_COMMIT && !(region.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        && (const char *) (memory + 8) <= (const char *) region.BaseAddress + region.RegionSize) {
        format_addr(loc, sizeof(loc), (void *) memory);
        snprintf(line, sizeof(line), "    memory near eax (%s): %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx", loc, memory[0],
                 memory[1], memory[2], memory[3], memory[4], memory[5], memory[6], memory[7]);
        __android_log_write(LOG_FATAL, "libc", line);
    }
}

static void raise_timer_resolution(void)
{
    typedef LONG (NTAPI *SetResolution)(ULONG, BOOLEAN, PULONG);
    typedef BOOL (WINAPI *SetInformation)(HANDLE, int, LPVOID, DWORD);
    SetResolution set_resolution = (SetResolution) GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetTimerResolution");
    SetInformation set_information = (SetInformation) GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation");
    ULONG throttling[3] = { 1, 4, 0 };
    ULONG current;
    if (set_information)
        set_information(GetCurrentProcess(), 4, throttling, sizeof(throttling));
    if (set_resolution)
        set_resolution(10000, TRUE, &current);
}

BOOL WINAPI DllMain(HINSTANCE sample, DWORD reason, LPVOID reserved)
{
    (void) sample;
    (void) reserved;
    if (reason == DLL_PROCESS_ATTACH)
        raise_timer_resolution();
    return TRUE;
}

static LONG CALLBACK crash_handler(EXCEPTION_POINTERS *info)
{
    DWORD kod = info->ExceptionRecord->ExceptionCode;
    char line[360];
    char loc[300];
    if (kod != EXCEPTION_ACCESS_VIOLATION && kod != EXCEPTION_ILLEGAL_INSTRUCTION && kod != EXCEPTION_STACK_OVERFLOW
        && kod != EXCEPTION_INT_DIVIDE_BY_ZERO && kod != EXCEPTION_PRIV_INSTRUCTION && kod != 0xC0000374 && kod != 0xC0000409)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedExchange(&reported, 1)) {
        if (reporting_tid != GetCurrentThreadId())
            Sleep(4000);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    reporting_tid = GetCurrentThreadId();
    format_addr(loc, sizeof(loc), info->ExceptionRecord->ExceptionAddress);
    snprintf(line, sizeof(line), "Fatal signal 0x%08lx at %s (access 0x%lx)", kod, loc,
             info->ExceptionRecord->NumberParameters > 1 ? (unsigned long) info->ExceptionRecord->ExceptionInformation[1] : 0UL);
    __android_log_write(LOG_FATAL, "libc", line);
    dump_registers(info->ContextRecord);
    scan_stack(info->ContextRecord);
    if (GetEnvironmentVariableA("COMPAT_CRASH_ALL", NULL, 0)) {
        dump_vm(info->ContextRecord);
        dump_other_threads();
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

__attribute__((constructor)) static void install_crash_handler(void)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    AddVectoredExceptionHandler(0, crash_handler);
}
