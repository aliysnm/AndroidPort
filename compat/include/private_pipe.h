#ifndef PRIVATE_PIPE_H
#define PRIVATE_PIPE_H

#include <windows.h>
#include <sddl.h>

static HANDLE private_pipe(const char *name, DWORD open_mode, DWORD pipe_mode, DWORD instances,
                           DWORD out_size, DWORD in_size)
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes), NULL, FALSE };
    HANDLE pipe;
    DWORD error;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;GA;;;OW)(A;;GA;;;SY)", SDDL_REVISION_1,
                                                              &attributes.lpSecurityDescriptor, NULL))
        return INVALID_HANDLE_VALUE;
    pipe = CreateNamedPipeA(name, open_mode, pipe_mode | PIPE_REJECT_REMOTE_CLIENTS, instances,
                            out_size, in_size, 0, &attributes);
    error = GetLastError();
    LocalFree(attributes.lpSecurityDescriptor);
    SetLastError(error);
    return pipe;
}

#endif
