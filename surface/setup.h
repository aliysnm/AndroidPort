#ifndef ANDROIDPORT_INSTALLER_H
#define ANDROIDPORT_INSTALLER_H

#include <windows.h>

#define INSTALL_MSG 0x41504b31u

void start_install(HWND window, const wchar_t *file_path);

#endif
