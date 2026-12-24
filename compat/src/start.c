#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <process.h>
#include <stdint.h>
#include <string.h>

int compat_run_dexopt(const char *const *argv)
{
    char program[MAX_PATH];
    char quoted[MAX_PATH + 3];
    const char *newVal[64];
    char *endPos;
    int i;
    intptr_t retVal;

    if (!GetModuleFileNameA(NULL, program, sizeof(program)))
        return -1;
    endPos = strrchr(program, '\\');
    if (!endPos || (size_t) (endPos - program) + sizeof("\\dexopt.exe") > sizeof(program))
        return -1;
    strcpy(endPos, "\\dexopt.exe");
    quoted[0] = '"';
    strcpy(quoted + 1, program);
    strcat(quoted, "\"");

    newVal[0] = quoted;
    for (i = 1; argv[i] && i < 63; i++)
        newVal[i] = argv[i];
    if (argv[i]) {
        errno = E2BIG;
        return -1;
    }
    newVal[i] = NULL;

    retVal = _spawnv(_P_WAIT, program, newVal);
    return (int) retVal;
}
