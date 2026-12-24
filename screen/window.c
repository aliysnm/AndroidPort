#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>

static uint32_t *pixelsBuf;
static int pixel_width;
static int pixel_height;

static LRESULT CALLBACK handleMsg(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_PAINT) {
        PAINTSTRUCT brush;
        RECT field;
        BITMAPINFO info = {0};
        HDC dc = BeginPaint(window, &brush);
        GetClientRect(window, &field);
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = pixel_width;
        info.bmiHeader.biHeight = -pixel_height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        StretchDIBits(dc, 0, 0, field.right, field.bottom, 0, 0, pixel_width, pixel_height,
                      pixelsBuf, &info, DIB_RGB_COLORS, SRCCOPY);
        EndPaint(window, &brush);
        return 0;
    }
    if (message == WM_TIMER) {
        DestroyWindow(window);
        return 0;
    }
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

int show_window(const void *pixelData, int widthPx, int heightPx, int sure_ms, const wchar_t *title)
{
    const uint32_t *srcRef = (const uint32_t *) pixelData;
    WNDCLASSW clsRef = {0};
    HWND window;
    RECT field;
    MSG message;
    int i, elemCount = widthPx * heightPx;
    int work_height, display_width, display_height;

    pixelsBuf = (uint32_t *) malloc((size_t) elemCount * 4);
    if (!pixelsBuf)
        return -1;
    for (i = 0; i < elemCount; i++) {
        uint32_t p = srcRef[i];
        pixelsBuf[i] = (p & 0xff00ff00u) | ((p & 0xffu) << 16) | ((p >> 16) & 0xffu);
    }
    pixel_width = widthPx;
    pixel_height = heightPx;

    SetProcessDPIAware();
    clsRef.lpfnWndProc = handleMsg;
    clsRef.hInstance = GetModuleHandleW(NULL);
    clsRef.hCursor = LoadCursorW(NULL, (LPCWSTR) IDC_ARROW);
    clsRef.lpszClassName = L"compat-screen";
    RegisterClassW(&clsRef);

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &field, 0);
    work_height = field.bottom - field.top - 80;
    display_height = heightPx < work_height ? heightPx : work_height;
    display_width = widthPx * display_height / heightPx;
    field.left = 0;
    field.top = 0;
    field.right = display_width;
    field.bottom = display_height;
    AdjustWindowRect(&field, WS_OVERLAPPEDWINDOW, FALSE);
    window = CreateWindowW(clsRef.lpszClassName, title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                            field.right - field.left, field.bottom - field.top, NULL, NULL, clsRef.hInstance, NULL);
    if (!window)
        return -1;
    if (sure_ms > 0)
        SetTimer(window, 1, (UINT) sure_ms, NULL);
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    free(pixelsBuf);
    return 0;
}
