#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "window_thread.h"
#include "setup.h"
#include "../android/input.h"
#include "view.h"
#include "../compat/include/private_pipe.h"

#define WM_REFRESH (WM_APP + 1)
#define WINDOW_STYLE WS_OVERLAPPEDWINDOW
#define RESIZE_TIMER 1
#define RESIZE_DELAY 300
#define MIN_CLIENT 360
#define EV_SYN_TYPE 0
#define EV_KEY_TYPE 1
#define EV_ABS_TYPE 3
#define ABS_X_CODE 0
#define ABS_Y_CODE 1
#define BTN_TOUCH_CODE 0x14a
#define KEY_BACK_CODE 158
#define KEY_HOME_CODE 172
#define KEY_MENU_CODE 139
#define KEY_RECENTS_CODE 580
#define KEY_SEARCH_CODE 217
#define KEY_AUDIO_DOWN 114
#define KEY_AUDIO_UP 115
#define KEY_POWER_CODE 116
#define WHEEL_STEP 96

static int screen_w;
static int screen_h;
static int phys_w;
static int phys_h;
static int start_w;
static int start_h;
static RECT screen_frame;
static volatile LONG screen_orientation;
static uint32_t *pixelsBuf;
static size_t pixels_capacity;
static int pixel_w;
static int pixel_h;
static SRWLOCK pixels_lock = SRWLOCK_INIT;
static HWND window;
static HANDLE ready;
static int is_pressed;
static int showWindow;

static HANDLE entry;
static HANDLE input_closed;
static SRWLOCK input_lock = SRWLOCK_INIT;

static HANDLE wheel_event;
static volatile LONG wheel_vert;
static volatile LONG wheel_horiz;
static volatile LONG wheel_pos;

static void (*redraw_request)(void);
static void (*resize_notify)(void);
static int sizing;
static int reported_w;
static int reported_h;
static int fullscreen;
static WINDOWPLACEMENT placement = { sizeof(placement) };

static void send_records(const InputRecord *records, int itemCount)
{
    DWORD written = 0;
    AcquireSRWLockExclusive(&input_lock);
    if (entry && !WriteFile(entry, records, (DWORD) (itemCount * sizeof(*records)), &written, NULL)) {
        entry = NULL;
        SetEvent(input_closed);
    }
    ReleaseSRWLockExclusive(&input_lock);
}

static void send_touch(int event, int x, int y)
{
    InputRecord k[5];
    int n = 0;
    int mx = screen_frame.left + x * (screen_frame.right - screen_frame.left) / screen_w;
    int my = screen_frame.top + y * (screen_frame.bottom - screen_frame.top) / screen_h;
    switch (screen_orientation) {
    case 1: x = phys_w - 1 - my; y = mx; break;
    case 2: x = phys_w - 1 - mx; y = phys_h - 1 - my; break;
    case 3: x = my; y = phys_h - 1 - mx; break;
    default: x = mx; y = my; break;
    }
    if (event != SWIN_RELEASE) {
        k[n].devId = INPUT_TOUCH; k[n].kind = EV_ABS_TYPE; k[n].kod = ABS_X_CODE; k[n].val = x; n++;
        k[n].devId = INPUT_TOUCH; k[n].kind = EV_ABS_TYPE; k[n].kod = ABS_Y_CODE; k[n].val = y; n++;
    }
    if (event != SWIN_MOVE) {
        k[n].devId = INPUT_TOUCH; k[n].kind = EV_KEY_TYPE; k[n].kod = BTN_TOUCH_CODE; k[n].val = event == SWIN_PRESS; n++;
    }
    k[n].devId = INPUT_TOUCH; k[n].kind = EV_SYN_TYPE; k[n].kod = 0; k[n].val = 0; n++;
    send_records(k, n);
}

static unsigned char held_keys[1024];

static void send_key(int kod, int pressed)
{
    InputRecord k[2];
    if (!kod)
        return;
    if (kod > 0 && kod < (int) sizeof(held_keys))
        held_keys[kod] = (unsigned char) pressed;
    k[0].devId = INPUT_KEYBOARD; k[0].kind = EV_KEY_TYPE; k[0].kod = kod; k[0].val = pressed;
    k[1].devId = INPUT_KEYBOARD; k[1].kind = EV_SYN_TYPE; k[1].kod = 0; k[1].val = 0;
    send_records(k, 2);
}

static DWORD WINAPI input_thread(LPVOID payload)
{
    (void) payload;
    for (;;) {
        HANDLE pipeHandle = private_pipe(INPUT_PIPE, PIPE_ACCESS_OUTBOUND, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 65536, 0);
        if (pipeHandle == INVALID_HANDLE_VALUE) {
            Sleep(500);
            continue;
        }
        if (ConnectNamedPipe(pipeHandle, NULL) || GetLastError() == ERROR_PIPE_CONNECTED) {
            AcquireSRWLockExclusive(&input_lock);
            entry = pipeHandle;
            ResetEvent(input_closed);
            ReleaseSRWLockExclusive(&input_lock);
            WaitForSingleObject(input_closed, INFINITE);
        }
        CloseHandle(pipeHandle);
    }
    return 0;
}

static int clamp(int val, int upper)
{
    return val < 0 ? 0 : (val >= upper ? upper - 1 : val);
}

static DWORD WINAPI wheel_thread(LPVOID payload)
{
    (void) payload;
    for (;;) {
        LONG vert, horiz, pos;
        int x, y, hx, hy, i;
        WaitForSingleObject(wheel_event, INFINITE);
        vert = InterlockedExchange(&wheel_vert, 0);
        horiz = InterlockedExchange(&wheel_horiz, 0);
        if (!vert && !horiz)
            continue;
        pos = wheel_pos;
        x = (int) (pos & 0xffff);
        y = (int) ((pos >> 16) & 0xffff);
        hx = x + horiz * (screen_w * 2 / 5) / WHEEL_DELTA;
        hy = y + vert * WHEEL_STEP / WHEEL_DELTA;
        send_touch(SWIN_PRESS, x, y);
        for (i = 1; i <= 8; i++) {
            Sleep(12);
            send_touch(SWIN_MOVE, clamp(x + (hx - x) * i / 8, screen_w), clamp(y + (hy - y) * i / 8, screen_h));
        }
        if (!horiz) {
            for (i = 0; i < 4; i++) {
                Sleep(20);
                send_touch(SWIN_MOVE, clamp(hx, screen_w), clamp(hy + (i & 1), screen_h));
            }
        }
        send_touch(SWIN_RELEASE, 0, 0);
        Sleep(10);
    }
    return 0;
}

static void screen_pos(HWND h, int cx, int cy, int *x, int *y)
{
    RECT r;
    View view;
    GetClientRect(h, &r);
    if (r.right <= 0 || r.bottom <= 0) {
        *x = *y = 0;
        return;
    }
    view = view_fit(r.right, r.bottom, screen_w, screen_h);
    *x = clamp((int) ((cx - view.left) / view.scale), screen_w);
    *y = clamp((int) ((cy - view.top) / view.scale), screen_h);
}

static void redraw(HWND h)
{
    if (redraw_request)
        redraw_request();
    else
        InvalidateRect(h, NULL, FALSE);
}

static void toggle_fullscreen(HWND h)
{
    MONITORINFO monitor = { sizeof(monitor) };
    LONG visible = GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE;
    fullscreen = !fullscreen;
    if (fullscreen) {
        GetWindowPlacement(h, &placement);
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &monitor);
        SetWindowLongW(h, GWL_STYLE, WS_POPUP | visible);
        SetWindowPos(h, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left,
                     monitor.rcMonitor.bottom - monitor.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(h, GWL_STYLE, WINDOW_STYLE | visible);
        SetWindowPlacement(h, &placement);
        SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    redraw(h);
}

static void report_size(HWND h)
{
    char path[MAX_PATH * 2];
    const char *root = getenv("COMPAT_ROOT");
    RECT r;
    FILE *f;
    GetClientRect(h, &r);
    if (IsIconic(h) || r.right <= 0 || r.bottom <= 0 || (r.right == reported_w && r.bottom == reported_h))
        return;
    reported_w = r.right;
    reported_h = r.bottom;
    if (root && !fullscreen && !IsZoomed(h)) {
        snprintf(path, sizeof(path), "%s\\data\\screen.txt", root);
        f = fopen(path, "wb");
        if (f) {
            fprintf(f, "%d %d\n", reported_w, reported_h);
            fclose(f);
        }
    }
    if (resize_notify)
        resize_notify();
}

static void mouse_touch(HWND h, int event, LPARAM l)
{
    int x, y;
    screen_pos(h, GET_X_LPARAM(l), GET_Y_LPARAM(l), &x, &y);
    send_touch(event, x, y);
}

static int to_linux_key(WPARAM vk, LPARAM l)
{
    int sc = (int) ((l >> 16) & 0xff);
    int isExtended = (int) ((l >> 24) & 1);
    switch (vk) {
    case VK_ESCAPE: case VK_BROWSER_BACK: return KEY_BACK_CODE;
    case VK_F1: case VK_BROWSER_HOME: return KEY_HOME_CODE;
    case VK_F2: case VK_APPS: return KEY_MENU_CODE;
    case VK_F3: return KEY_RECENTS_CODE;
    case VK_F4: case VK_BROWSER_SEARCH: return KEY_SEARCH_CODE;
    case VK_F9: case VK_VOLUME_DOWN: return KEY_AUDIO_DOWN;
    case VK_F10: case VK_VOLUME_UP: return KEY_AUDIO_UP;
    case VK_F12: return KEY_POWER_CODE;
    default: break;
    }
    if (isExtended) {
        switch (sc) {
        case 0x1c: return 96;
        case 0x1d: return 97;
        case 0x35: return 98;
        case 0x38: return 100;
        case 0x47: return 102;
        case 0x48: return 103;
        case 0x49: return 104;
        case 0x4b: return 105;
        case 0x4d: return 106;
        case 0x4f: return 107;
        case 0x50: return 108;
        case 0x51: return 109;
        case 0x52: return 110;
        case 0x53: return 111;
        default: return 0;
        }
    }
    return sc >= 1 && sc <= 88 ? sc : 0;
}

static void release_keys(void)
{
    int kod;
    for (kod = 1; kod < (int) sizeof(held_keys); kod++) {
        if (held_keys[kod])
            send_key(kod, 0);
    }
}

static void open_settings(void)
{
    wchar_t path[MAX_PATH], command[MAX_PATH + 4];
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    wchar_t *slash;
    HWND existing = FindWindowW(L"AndroidPortSettings", NULL);
    release_keys();
    if (existing) {
        ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return;
    }
    if (!GetModuleFileNameW(NULL, path, MAX_PATH))
        return;
    slash = wcsrchr(path, L'\\');
    if (!slash || slash - path + 16 > MAX_PATH)
        return;
    wcscpy(slash + 1, L"settings.exe");
    _snwprintf(command, MAX_PATH + 4, L"\"%ls\"", path);
    command[MAX_PATH + 3] = 0;
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    if (CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

static int is_altgr_ctrl(HWND h, WPARAM w, LPARAM l)
{
    MSG nextItem;
    if (w != VK_CONTROL || (l & (1 << 24)))
        return 0;
    if (!PeekMessageW(&nextItem, h, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE))
        return 0;
    return nextItem.wParam == VK_MENU && (nextItem.lParam & (1 << 24)) && nextItem.time == (DWORD) GetMessageTime();
}

static void window_rect(RECT *pos)
{
    RECT field, wsFrame;
    int w, h, max_w, max_h, x, y, breadth, span;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &field, 0);
    memset(&wsFrame, 0, sizeof(wsFrame));
    AdjustWindowRect(&wsFrame, WINDOW_STYLE, FALSE);
    max_w = wsFrame.right - wsFrame.left;
    max_h = wsFrame.bottom - wsFrame.top;
    breadth = start_w;
    span = start_h;
    w = breadth;
    h = span;
    if (h > field.bottom - field.top - max_h) {
        h = field.bottom - field.top - max_h;
        w = h * breadth / span;
    }
    if (w > field.right - field.left - max_w) {
        w = field.right - field.left - max_w;
        h = w * span / breadth;
    }
    x = field.left + (field.right - field.left - w - max_w) / 2;
    y = field.top + (field.bottom - field.top - h - max_h) / 2;
    pos->left = x > field.left ? x : field.left;
    pos->top = y > field.top ? y : field.top;
    pos->right = w + max_w;
    pos->bottom = h + max_h;
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_SIZE:
        redraw(h);
        if (!sizing && w != SIZE_MINIMIZED)
            SetTimer(h, RESIZE_TIMER, RESIZE_DELAY, NULL);
        return 0;
    case WM_ENTERSIZEMOVE:
        sizing = 1;
        KillTimer(h, RESIZE_TIMER);
        return 0;
    case WM_EXITSIZEMOVE:
        sizing = 0;
        report_size(h);
        return 0;
    case WM_TIMER:
        if (w == RESIZE_TIMER) {
            KillTimer(h, RESIZE_TIMER);
            report_size(h);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *limits = (MINMAXINFO *) l;
        RECT border = { 0, 0, MIN_CLIENT, MIN_CLIENT };
        AdjustWindowRect(&border, WINDOW_STYLE, FALSE);
        limits->ptMinTrackSize.x = border.right - border.left;
        limits->ptMinTrackSize.y = border.bottom - border.top;
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BITMAPINFO info;
        RECT r;
        HDC dc;
        View view;
        int width, height;
        if (redraw_request) {
            ValidateRect(h, NULL);
            redraw_request();
            return 0;
        }
        dc = BeginPaint(h, &ps);
        GetClientRect(h, &r);
        memset(&info, 0, sizeof(info));
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        AcquireSRWLockShared(&pixels_lock);
        info.bmiHeader.biWidth = pixel_w;
        info.bmiHeader.biHeight = -pixel_h;
        if (!pixelsBuf) {
            FillRect(dc, &r, (HBRUSH) GetStockObject(BLACK_BRUSH));
        } else if (r.right == pixel_w && r.bottom == pixel_h) {
            SetDIBitsToDevice(dc, 0, 0, pixel_w, pixel_h, 0, 0, 0, pixel_h, pixelsBuf, &info, DIB_RGB_COLORS);
        } else {
            view = view_fit(r.right, r.bottom, pixel_w, pixel_h);
            width = (int) (pixel_w * view.scale);
            height = (int) (pixel_h * view.scale);
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, NULL);
            StretchDIBits(dc, (int) view.left, (int) view.top, width, height, 0, 0, pixel_w, pixel_h, pixelsBuf, &info, DIB_RGB_COLORS, SRCCOPY);
            ExcludeClipRect(dc, (int) view.left, (int) view.top, (int) view.left + width, (int) view.top + height);
            FillRect(dc, &r, (HBRUSH) GetStockObject(BLACK_BRUSH));
        }
        ReleaseSRWLockShared(&pixels_lock);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        is_pressed = 1;
        SetCapture(h);
        mouse_touch(h, SWIN_PRESS, l);
        return 0;
    case WM_MOUSEMOVE:
        if (is_pressed)
            mouse_touch(h, SWIN_MOVE, l);
        return 0;
    case WM_LBUTTONUP:
        if (is_pressed) {
            is_pressed = 0;
            ReleaseCapture();
            mouse_touch(h, SWIN_MOVE, l);
            mouse_touch(h, SWIN_RELEASE, l);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (is_pressed) {
            is_pressed = 0;
            send_touch(SWIN_RELEASE, 0, 0);
        }
        return 0;
    case WM_RBUTTONDOWN:
        send_key(KEY_BACK_CODE, 1);
        return 0;
    case WM_RBUTTONUP:
        send_key(KEY_BACK_CODE, 0);
        return 0;
    case WM_MBUTTONDOWN:
        send_key(KEY_HOME_CODE, 1);
        return 0;
    case WM_MBUTTONUP:
        send_key(KEY_HOME_CODE, 0);
        return 0;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        POINT p;
        int x, y;
        p.x = GET_X_LPARAM(l);
        p.y = GET_Y_LPARAM(l);
        ScreenToClient(h, &p);
        screen_pos(h, p.x, p.y, &x, &y);
        if (is_pressed)
            return 0;
        InterlockedExchange(&wheel_pos, (LONG) (x | (y << 16)));
        if (m == WM_MOUSEHWHEEL)
            InterlockedExchangeAdd(&wheel_horiz, -GET_WHEEL_DELTA_WPARAM(w));
        else if (GET_KEYSTATE_WPARAM(w) & MK_SHIFT)
            InterlockedExchangeAdd(&wheel_horiz, GET_WHEEL_DELTA_WPARAM(w));
        else
            InterlockedExchangeAdd(&wheel_vert, GET_WHEEL_DELTA_WPARAM(w));
        SetEvent(wheel_event);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (w == VK_F4 && (GetKeyState(VK_MENU) & 0x8000))
            break;
        if (w == VK_F11 || (w == VK_RETURN && (GetKeyState(VK_MENU) & 0x8000))) {
            if (!(l & (1 << 30)))
                toggle_fullscreen(h);
            return 0;
        }
        if (w == 'S' && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)
            && !(GetKeyState(VK_MENU) & 0x8000)) {
            if (!(l & (1 << 30)))
                open_settings();
            return 0;
        }
        if (!(l & (1 << 30)) && !is_altgr_ctrl(h, w, l))
            send_key(to_linux_key(w, l), 1);
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (w == VK_F11)
            return 0;
        send_key(to_linux_key(w, l), 0);
        return 0;
    case WM_KILLFOCUS:
        release_keys();
        break;
    case WM_DROPFILES: {
        HDROP dropped = (HDROP) w;
        UINT i, itemCount = DragQueryFileW(dropped, 0xffffffff, NULL, 0);
        wchar_t file_path[MAX_PATH];
        for (i = 0; i < itemCount; i++) {
            if (DragQueryFileW(dropped, i, file_path, MAX_PATH))
                start_install(h, file_path);
        }
        DragFinish(dropped);
        return 0;
    }
    case WM_COPYDATA: {
        const COPYDATASTRUCT *clientSock = (const COPYDATASTRUCT *) l;
        wchar_t file_path[MAX_PATH];
        if (clientSock->dwData != INSTALL_MSG || clientSock->cbData < sizeof(wchar_t) || clientSock->cbData > sizeof(file_path))
            return FALSE;
        memcpy(file_path, clientSock->lpData, clientSock->cbData);
        file_path[clientSock->cbData / sizeof(wchar_t) - 1] = 0;
        start_install(h, file_path);
        return TRUE;
    }
    case WM_REFRESH:
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        PostQuitMessage(0);
        ExitProcess(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI window_thread(LPVOID payload)
{
    WNDCLASSW clsRef;
    RECT pos;
    MSG message;
    const wchar_t *title = (const wchar_t *) payload;
    SetProcessDPIAware();
    memset(&clsRef, 0, sizeof(clsRef));
    clsRef.lpfnWndProc = wnd_proc;
    clsRef.hInstance = GetModuleHandleW(NULL);
    clsRef.hCursor = LoadCursor(NULL, IDC_ARROW);
    clsRef.hIcon = LoadIconW(clsRef.hInstance, MAKEINTRESOURCEW(1));
    clsRef.lpszClassName = L"CompatSurface";
    RegisterClassW(&clsRef);
    window_rect(&pos);
    window = CreateWindowExW(0, clsRef.lpszClassName, title, WINDOW_STYLE | (showWindow ? WS_VISIBLE : 0),
                              pos.left, pos.top, pos.right, pos.bottom, NULL, NULL, clsRef.hInstance, NULL);
    SetEvent(ready);
    if (!window)
        return 1;
    DragAcceptFiles(window, TRUE);
    {
        wchar_t file_path[MAX_PATH];
        DWORD span = GetEnvironmentVariableW(L"ANDROID_INSTALL", file_path, MAX_PATH);
        if (span && span < MAX_PATH)
            start_install(window, file_path);
    }
    while (GetMessageW(&message, NULL, 0, 0) > 0)
        DispatchMessageW(&message);
    return 0;
}

static void write_kcm_char(FILE *f, const char *properties, wchar_t c)
{
    if (c >= 32)
        fprintf(f, "    %s: '\\u%04x'\n", properties, (unsigned) c);
}

static wchar_t key_to_char(HKL kbdLayout, UINT sc, int shift, int caps, int altgr)
{
    BYTE status[256];
    wchar_t textStr[8];
    int n;
    UINT vk = MapVirtualKeyExW(sc, MAPVK_VSC_TO_VK_EX, kbdLayout);
    if (!vk)
        return 0;
    memset(status, 0, sizeof(status));
    if (shift)
        status[VK_SHIFT] = 0x80;
    if (caps)
        status[VK_CAPITAL] = 0x01;
    if (altgr) {
        status[VK_CONTROL] = 0x80;
        status[VK_MENU] = 0x80;
    }
    n = ToUnicodeEx(vk, sc, status, textStr, 8, 4, kbdLayout);
    return n != 0 ? textStr[0] : 0;
}

static void write_kcm_file(void)
{
    static const struct { UINT sc; const char *itemName; } key_table[] = {
        { 41, "GRAVE" }, { 2, "1" }, { 3, "2" }, { 4, "3" }, { 5, "4" }, { 6, "5" }, { 7, "6" }, { 8, "7" }, { 9, "8" },
        { 10, "9" }, { 11, "0" }, { 12, "MINUS" }, { 13, "EQUALS" }, { 16, "Q" }, { 17, "W" }, { 18, "E" }, { 19, "R" },
        { 20, "T" }, { 21, "Y" }, { 22, "U" }, { 23, "I" }, { 24, "O" }, { 25, "P" }, { 26, "LEFT_BRACKET" },
        { 27, "RIGHT_BRACKET" }, { 30, "A" }, { 31, "S" }, { 32, "D" }, { 33, "F" }, { 34, "G" }, { 35, "H" },
        { 36, "J" }, { 37, "K" }, { 38, "L" }, { 39, "SEMICOLON" }, { 40, "APOSTROPHE" }, { 43, "BACKSLASH" },
        { 86, "PLUS" }, { 44, "Z" }, { 45, "X" }, { 46, "C" }, { 47, "V" }, { 48, "B" }, { 49, "N" }, { 50, "M" },
        { 51, "COMMA" }, { 52, "PERIOD" }, { 53, "SLASH" }
    };
    char file_path[MAX_PATH * 2];
    const char *root = getenv("COMPAT_ROOT");
    HKL kbdLayout = GetKeyboardLayout(0);
    FILE *f;
    unsigned int i;
    if (!root)
        return;
    snprintf(file_path, sizeof(file_path), "%s\\data\\system\\window.kcm", root);
    f = fopen(file_path, "wb");
    if (!f)
        return;
    fprintf(f, "type OVERLAY\n\nmap key 86 PLUS\n");
    for (i = 0; i < sizeof(key_table) / sizeof(key_table[0]); i++) {
        wchar_t baseChar = key_to_char(kbdLayout, key_table[i].sc, 0, 0, 0);
        wchar_t grown = key_to_char(kbdLayout, key_table[i].sc, 1, 0, 0);
        wchar_t labelChar = baseChar;
        if (baseChar < 32)
            continue;
        CharUpperBuffW(&labelChar, 1);
        fprintf(f, "\nkey %s {\n", key_table[i].itemName);
        write_kcm_char(f, "label", labelChar);
        write_kcm_char(f, "number", baseChar);
        write_kcm_char(f, "base", baseChar);
        write_kcm_char(f, "shift", grown);
        write_kcm_char(f, "capslock", key_to_char(kbdLayout, key_table[i].sc, 0, 1, 0));
        write_kcm_char(f, "shift+capslock", key_to_char(kbdLayout, key_table[i].sc, 1, 1, 0));
        write_kcm_char(f, "ralt", key_to_char(kbdLayout, key_table[i].sc, 0, 0, 1));
        fprintf(f, "}\n");
    }
    fclose(f);
}

int swin_start(int panel_width, int panel_height, int window_width, int window_height, const wchar_t *title, int isVisible)
{
    screen_w = phys_w = panel_width;
    screen_h = phys_h = panel_height;
    start_w = window_width;
    start_h = window_height;
    SetRect(&screen_frame, 0, 0, panel_width, panel_height);
    showWindow = isVisible;
    write_kcm_file();
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    input_closed = CreateEventW(NULL, TRUE, FALSE, NULL);
    wheel_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!CreateThread(NULL, 0, input_thread, NULL, 0, NULL) || !CreateThread(NULL, 0, wheel_thread, NULL, 0, NULL)
        || !CreateThread(NULL, 0, window_thread, (LPVOID) title, 0, NULL))
        return -1;
    WaitForSingleObject(ready, 5000);
    return 0;
}

void swin_show(const uint32_t *rgba, int widthPx, int heightPx)
{
    size_t i, n = (size_t) widthPx * heightPx;
    AcquireSRWLockExclusive(&pixels_lock);
    if (n > pixels_capacity) {
        uint32_t *grown = (uint32_t *) realloc(pixelsBuf, n * 4);
        if (!grown) {
            ReleaseSRWLockExclusive(&pixels_lock);
            return;
        }
        pixelsBuf = grown;
        pixels_capacity = n;
    }
    pixel_w = widthPx;
    pixel_h = heightPx;
    for (i = 0; i < n; i++) {
        uint32_t p = rgba[i];
        pixelsBuf[i] = (p & 0xff00ff00u) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
    }
    ReleaseSRWLockExclusive(&pixels_lock);
    if (window)
        PostMessageW(window, WM_REFRESH, 0, 0);
}

HWND yp_window(void)
{
    return window;
}

void yp_set_redraw(void (*request)(void))
{
    redraw_request = request;
}

void yp_set_resized(void (*notify)(void))
{
    resize_notify = notify;
}

void yp_client_size(int *width, int *height)
{
    RECT r = { 0, 0, 0, 0 };
    GetClientRect(window, &r);
    *width = r.right;
    *height = r.bottom;
}

void yp_set_screen(int width, int height, int direction, int left, int top, int right, int bottom)
{
    screen_w = width;
    screen_h = height;
    SetRect(&screen_frame, left, top, right, bottom);
    InterlockedExchange(&screen_orientation, direction);
}

int swin_save(const char *file_path)
{
    BITMAPFILEHEADER file_ops;
    BITMAPINFOHEADER info;
    HANDLE h;
    DWORD written;
    DWORD span;
    h = CreateFileA(file_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    memset(&file_ops, 0, sizeof(file_ops));
    memset(&info, 0, sizeof(info));
    AcquireSRWLockShared(&pixels_lock);
    span = (DWORD) pixel_w * pixel_h * 4;
    file_ops.bfType = 0x4D42;
    file_ops.bfOffBits = sizeof(file_ops) + sizeof(info);
    file_ops.bfSize = file_ops.bfOffBits + span;
    info.biSize = sizeof(info);
    info.biWidth = pixel_w;
    info.biHeight = -pixel_h;
    info.biPlanes = 1;
    info.biBitCount = 32;
    WriteFile(h, &file_ops, sizeof(file_ops), &written, NULL);
    WriteFile(h, &info, sizeof(info), &written, NULL);
    WriteFile(h, pixelsBuf, span, &written, NULL);
    ReleaseSRWLockShared(&pixels_lock);
    CloseHandle(h);
    return 0;
}
