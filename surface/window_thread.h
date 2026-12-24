#ifndef WINDOW_HOST_H
#define WINDOW_HOST_H

#include <stdint.h>
#include <wchar.h>

#define SWIN_PRESS 0
#define SWIN_RELEASE 1
#define SWIN_MOVE 2

#ifdef __cplusplus
extern "C" {
#endif

int swin_start(int panel_width, int panel_height, int window_width, int window_height, const wchar_t *title, int isVisible);
void swin_show(const uint32_t *rgba, int widthPx, int heightPx);
int swin_save(const char *file_path);
struct HWND__ *yp_window(void);
void yp_set_redraw(void (*request)(void));
void yp_set_resized(void (*notify)(void));
void yp_client_size(int *width, int *height);
void yp_set_screen(int width, int height, int direction, int left, int top, int right, int bottom);

#ifdef __cplusplus
}
#endif

#endif
