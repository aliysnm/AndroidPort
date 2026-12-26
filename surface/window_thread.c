#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <SDL2/SDL.h>
#include "../android/input.h"
#include "setup.h"
#include "view.h"
#include "window_thread.h"

static SDL_Window *sdl_win = NULL;
static SDL_Renderer *sdl_ren = NULL;
static SDL_Texture *sdl_tex = NULL;
static int tex_w = 0;
static int tex_h = 0;

static pthread_mutex_t frame_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t *frame_buf = NULL;
static int frame_w = 0;
static int frame_h = 0;
static int frame_dirty = 0;

static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static int panel_w = 1280;
static int panel_h = 800;
static int win_w = 1280;
static int win_h = 800;
static int client_w = 1280;
static int client_h = 800;
static int screen_w = 1280;
static int screen_h = 800;
static int screen_dir = 0;
static int frame_left = 0;
static int frame_top = 0;
static int frame_right = 1280;
static int frame_bottom = 800;
static int visible_flag = 1;
static int fullscreen_flag = 0;
static int mouse_down = 0;
static int last_mx = 0;
static int last_my = 0;
static uint64_t resize_due_ms = 0;
static char win_title[128] = "Android";

static void (*redraw_cb)(void) = NULL;
static void (*resized_cb)(void) = NULL;

static pthread_mutex_t ready_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready_cond = PTHREAD_COND_INITIALIZER;
static int ready_state = 0;

static pthread_mutex_t input_lock = PTHREAD_MUTEX_INITIALIZER;
static int input_client_fd = -1;

static pthread_mutex_t wheel_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wheel_cond = PTHREAD_COND_INITIALIZER;
static int wheel_dx = 0;
static int wheel_dy = 0;
static int wheel_x = 0;
static int wheel_y = 0;
static int stop_all = 0;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000ULL + (uint64_t) (ts.tv_nsec / 1000000L);
}

static void runtime_dir(char *out, size_t size)
{
    const char *rt = getenv("ANDROIDPORT_RUNTIME");
    if (!rt || !*rt)
        rt = "/tmp/androidport";
    mkdir(rt, 0700);
    snprintf(out, size, "%s", rt);
}

static void send_input(int32_t dev, int32_t kind, int32_t code, int32_t val)
{
    InputRecord rec;
    rec.devId = dev;
    rec.kind = kind;
    rec.kod = code;
    rec.val = val;
    pthread_mutex_lock(&input_lock);
    if (input_client_fd >= 0) {
        const unsigned char *p = (const unsigned char *) &rec;
        size_t left = sizeof(rec);
        while (left > 0) {
            ssize_t n = send(input_client_fd, p, left, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                close(input_client_fd);
                input_client_fd = -1;
                break;
            }
            p += (size_t) n;
            left -= (size_t) n;
        }
    }
    pthread_mutex_unlock(&input_lock);
}

static void send_key_event(int32_t scancode, int pressed)
{
    send_input(INPUT_KEYBOARD, EV_KEY, scancode, pressed ? 1 : 0);
    send_input(INPUT_KEYBOARD, EV_SYN, SYN_REPORT, 0);
}

static void map_touch(int cx, int cy, int *tx, int *ty)
{
    int cw, ch, sw, sh, dir, fl, ft, fr, fb;
    View v;
    float lx, ly, fx, fy, px, py;
    pthread_mutex_lock(&state_lock);
    cw = client_w > 0 ? client_w : 1;
    ch = client_h > 0 ? client_h : 1;
    sw = screen_w > 0 ? screen_w : 1;
    sh = screen_h > 0 ? screen_h : 1;
    dir = screen_dir;
    fl = frame_left;
    ft = frame_top;
    fr = frame_right;
    fb = frame_bottom;
    pthread_mutex_unlock(&state_lock);
    v = view_fit(sw, sh, cw, ch);
    lx = ((float) cx - v.left) / (v.scale > 0.0f ? v.scale : 1.0f);
    ly = ((float) cy - v.top) / (v.scale > 0.0f ? v.scale : 1.0f);
    if (lx < 0.0f) lx = 0.0f;
    if (ly < 0.0f) ly = 0.0f;
    if (lx > (float) sw) lx = (float) sw;
    if (ly > (float) sh) ly = (float) sh;
    fx = (float) fl + (lx / (float) sw) * (float) (fr - fl);
    fy = (float) ft + (ly / (float) sh) * (float) (fb - ft);
    if (dir == 1) {
        px = (float) panel_w - fy;
        py = fx;
    } else if (dir == 2) {
        px = (float) panel_w - fx;
        py = (float) panel_h - fy;
    } else if (dir == 3) {
        px = fy;
        py = (float) panel_h - fx;
    } else {
        px = fx;
        py = fy;
    }
    if (px < 0.0f) px = 0.0f;
    if (py < 0.0f) py = 0.0f;
    if (px >= (float) panel_w) px = (float) (panel_w - 1);
    if (py >= (float) panel_h) py = (float) (panel_h - 1);
    *tx = (int) px;
    *ty = (int) py;
}

static void send_touch(int cx, int cy, int action)
{
    int tx = 0, ty = 0;
    map_touch(cx, cy, &tx, &ty);
    send_input(INPUT_TOUCH, EV_ABS, ABS_X, tx);
    send_input(INPUT_TOUCH, EV_ABS, ABS_Y, ty);
    if (action == SWIN_PRESS)
        send_input(INPUT_TOUCH, EV_KEY, BTN_TOUCH, 1);
    else if (action == SWIN_RELEASE)
        send_input(INPUT_TOUCH, EV_KEY, BTN_TOUCH, 0);
    send_input(INPUT_TOUCH, EV_SYN, SYN_REPORT, 0);
}

static void *input_server_thread(void *arg)
{
    char rt[256];
    char path[108];
    struct sockaddr_un addr;
    int srv;
    (void) arg;
    runtime_dir(rt, sizeof(rt));
    snprintf(path, sizeof(path), "%s/%s", rt, INPUT_SOCK_NAME);
    unlink(path);
    srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (srv < 0)
        return NULL;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    if (bind(srv, (struct sockaddr *) &addr, sizeof(addr)) != 0 || listen(srv, 4) != 0) {
        close(srv);
        return NULL;
    }
    chmod(path, 0600);
    while (!stop_all) {
        int cli = accept4(srv, NULL, NULL, SOCK_CLOEXEC);
        if (cli < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        pthread_mutex_lock(&input_lock);
        if (input_client_fd >= 0)
            close(input_client_fd);
        input_client_fd = cli;
        pthread_mutex_unlock(&input_lock);
    }
    close(srv);
    return NULL;
}

static void *install_server_thread(void *arg)
{
    char rt[256];
    char path[108];
    struct sockaddr_un addr;
    int srv;
    (void) arg;
    runtime_dir(rt, sizeof(rt));
    snprintf(path, sizeof(path), "%s/install.sock", rt);
    unlink(path);
    srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (srv < 0)
        return NULL;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    if (bind(srv, (struct sockaddr *) &addr, sizeof(addr)) != 0 || listen(srv, 8) != 0) {
        close(srv);
        return NULL;
    }
    chmod(path, 0600);
    while (!stop_all) {
        int cli = accept4(srv, NULL, NULL, SOCK_CLOEXEC);
        char apk[2048];
        ssize_t n;
        if (cli < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        n = recv(cli, apk, sizeof(apk) - 1, 0);
        close(cli);
        if (n > 0) {
            apk[n] = 0;
            apk[strcspn(apk, "\r\n")] = 0;
            if (!strcmp(apk, "focus")) {
                if (sdl_win)
                    SDL_RaiseWindow(sdl_win);
            } else if (apk[0]) {
                start_install(sdl_win, apk);
            }
        }
    }
    close(srv);
    return NULL;
}

static void *wheel_thread(void *arg)
{
    (void) arg;
    for (;;) {
        int dx, dy, cx, cy, i;
        pthread_mutex_lock(&wheel_lock);
        while (!stop_all && wheel_dx == 0 && wheel_dy == 0)
            pthread_cond_wait(&wheel_cond, &wheel_lock);
        if (stop_all) {
            pthread_mutex_unlock(&wheel_lock);
            return NULL;
        }
        dx = wheel_dx;
        dy = wheel_dy;
        cx = wheel_x;
        cy = wheel_y;
        wheel_dx = 0;
        wheel_dy = 0;
        pthread_mutex_unlock(&wheel_lock);
        send_touch(cx, cy, SWIN_PRESS);
        for (i = 1; i <= 8; i++) {
            usleep(8000);
            send_touch(cx + (dx * i) / 8, cy + (dy * i) / 8, SWIN_MOVE);
        }
        usleep(12000);
        send_touch(cx + dx, cy + dy, SWIN_RELEASE);
    }
}

static void spawn_settings(void)
{
    const char *bin64 = getenv("ANDROID_BIN64");
    char program[2048];
    pid_t pid;
    if (bin64 && *bin64) {
        snprintf(program, sizeof(program), "%s/settings", bin64);
    } else {
        char exe[2048];
        char *slash;
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if (n <= 0)
            return;
        exe[n] = 0;
        slash = strrchr(exe, '/');
        if (!slash)
            return;
        *slash = 0;
        snprintf(program, sizeof(program), "%s/settings", exe);
    }
    pid = fork();
    if (pid == 0) {
        char *argv[] = { (char *) "settings", NULL };
        execv(program, argv);
        _exit(127);
    }
}

static int sdl_to_evdev(SDL_Scancode sc)
{
    switch (sc) {
    case SDL_SCANCODE_ESCAPE: return KEY_BACK;
    case SDL_SCANCODE_1: return KEY_1;
    case SDL_SCANCODE_2: return KEY_2;
    case SDL_SCANCODE_3: return KEY_3;
    case SDL_SCANCODE_4: return KEY_4;
    case SDL_SCANCODE_5: return KEY_5;
    case SDL_SCANCODE_6: return KEY_6;
    case SDL_SCANCODE_7: return KEY_7;
    case SDL_SCANCODE_8: return KEY_8;
    case SDL_SCANCODE_9: return KEY_9;
    case SDL_SCANCODE_0: return KEY_0;
    case SDL_SCANCODE_MINUS: return KEY_MINUS;
    case SDL_SCANCODE_EQUALS: return KEY_EQUAL;
    case SDL_SCANCODE_BACKSPACE: return KEY_BACKSPACE;
    case SDL_SCANCODE_TAB: return KEY_TAB;
    case SDL_SCANCODE_Q: return KEY_Q;
    case SDL_SCANCODE_W: return KEY_W;
    case SDL_SCANCODE_E: return KEY_E;
    case SDL_SCANCODE_R: return KEY_R;
    case SDL_SCANCODE_T: return KEY_T;
    case SDL_SCANCODE_Y: return KEY_Y;
    case SDL_SCANCODE_U: return KEY_U;
    case SDL_SCANCODE_I: return KEY_I;
    case SDL_SCANCODE_O: return KEY_O;
    case SDL_SCANCODE_P: return KEY_P;
    case SDL_SCANCODE_LEFTBRACKET: return KEY_LEFTBRACE;
    case SDL_SCANCODE_RIGHTBRACKET: return KEY_RIGHTBRACE;
    case SDL_SCANCODE_RETURN: return KEY_ENTER;
    case SDL_SCANCODE_LCTRL: return KEY_LEFTCTRL;
    case SDL_SCANCODE_A: return KEY_A;
    case SDL_SCANCODE_S: return KEY_S;
    case SDL_SCANCODE_D: return KEY_D;
    case SDL_SCANCODE_F: return KEY_F;
    case SDL_SCANCODE_G: return KEY_G;
    case SDL_SCANCODE_H: return KEY_H;
    case SDL_SCANCODE_J: return KEY_J;
    case SDL_SCANCODE_K: return KEY_K;
    case SDL_SCANCODE_L: return KEY_L;
    case SDL_SCANCODE_SEMICOLON: return KEY_SEMICOLON;
    case SDL_SCANCODE_APOSTROPHE: return KEY_APOSTROPHE;
    case SDL_SCANCODE_GRAVE: return KEY_GRAVE;
    case SDL_SCANCODE_LSHIFT: return KEY_LEFTSHIFT;
    case SDL_SCANCODE_BACKSLASH: return KEY_BACKSLASH;
    case SDL_SCANCODE_Z: return KEY_Z;
    case SDL_SCANCODE_X: return KEY_X;
    case SDL_SCANCODE_C: return KEY_C;
    case SDL_SCANCODE_V: return KEY_V;
    case SDL_SCANCODE_B: return KEY_B;
    case SDL_SCANCODE_N: return KEY_N;
    case SDL_SCANCODE_M: return KEY_M;
    case SDL_SCANCODE_COMMA: return KEY_COMMA;
    case SDL_SCANCODE_PERIOD: return KEY_DOT;
    case SDL_SCANCODE_SLASH: return KEY_SLASH;
    case SDL_SCANCODE_RSHIFT: return KEY_RIGHTSHIFT;
    case SDL_SCANCODE_LALT: return KEY_LEFTALT;
    case SDL_SCANCODE_SPACE: return KEY_SPACE;
    case SDL_SCANCODE_CAPSLOCK: return KEY_CAPSLOCK;
    case SDL_SCANCODE_F1: return KEY_HOMEPAGE;
    case SDL_SCANCODE_F2: return KEY_MENU;
    case SDL_SCANCODE_F3: return 580;
    case SDL_SCANCODE_F4: return KEY_SEARCH;
    case SDL_SCANCODE_F9: return KEY_VOLUMEDOWN;
    case SDL_SCANCODE_F10: return KEY_VOLUMEUP;
    case SDL_SCANCODE_F12: return KEY_POWER;
    case SDL_SCANCODE_RCTRL: return KEY_RIGHTCTRL;
    case SDL_SCANCODE_RALT: return KEY_RIGHTALT;
    case SDL_SCANCODE_HOME: return KEY_HOME;
    case SDL_SCANCODE_UP: return KEY_UP;
    case SDL_SCANCODE_PAGEUP: return KEY_PAGEUP;
    case SDL_SCANCODE_LEFT: return KEY_LEFT;
    case SDL_SCANCODE_RIGHT: return KEY_RIGHT;
    case SDL_SCANCODE_END: return KEY_END;
    case SDL_SCANCODE_DOWN: return KEY_DOWN;
    case SDL_SCANCODE_PAGEDOWN: return KEY_PAGEDOWN;
    case SDL_SCANCODE_INSERT: return KEY_INSERT;
    case SDL_SCANCODE_DELETE: return KEY_DELETE;
    case SDL_SCANCODE_KP_ENTER: return KEY_KPENTER;
    case SDL_SCANCODE_KP_0: return KEY_KP0;
    case SDL_SCANCODE_KP_1: return KEY_KP1;
    case SDL_SCANCODE_KP_2: return KEY_KP2;
    case SDL_SCANCODE_KP_3: return KEY_KP3;
    case SDL_SCANCODE_KP_4: return KEY_KP4;
    case SDL_SCANCODE_KP_5: return KEY_KP5;
    case SDL_SCANCODE_KP_6: return KEY_KP6;
    case SDL_SCANCODE_KP_7: return KEY_KP7;
    case SDL_SCANCODE_KP_8: return KEY_KP8;
    case SDL_SCANCODE_KP_9: return KEY_KP9;
    default: return 0;
    }
}

static void save_screen_size(int w, int h)
{
    const char *root = getenv("COMPAT_ROOT");
    char path[2048];
    FILE *f;
    if (!root || !*root || w < 320 || h < 320)
        return;
    snprintf(path, sizeof(path), "%s/data/screen.txt", root);
    f = fopen(path, "wb");
    if (f) {
        fprintf(f, "%d %d\n", w, h);
        fclose(f);
    }
}

static void present_frame(void)
{
    int fw = 0, fh = 0, cw = 0, ch = 0;
    uint32_t *copy = NULL;
    if (!sdl_ren)
        return;
    pthread_mutex_lock(&frame_lock);
    if (frame_buf && frame_w > 0 && frame_h > 0 && frame_dirty) {
        size_t bytes = (size_t) frame_w * (size_t) frame_h * 4;
        copy = (uint32_t *) malloc(bytes);
        if (copy) {
            memcpy(copy, frame_buf, bytes);
            fw = frame_w;
            fh = frame_h;
            frame_dirty = 0;
        }
    }
    pthread_mutex_unlock(&frame_lock);
    if (copy) {
        if (!sdl_tex || tex_w != fw || tex_h != fh) {
            if (sdl_tex)
                SDL_DestroyTexture(sdl_tex);
            sdl_tex = SDL_CreateTexture(sdl_ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, fw, fh);
            tex_w = fw;
            tex_h = fh;
        }
        if (sdl_tex)
            SDL_UpdateTexture(sdl_tex, NULL, copy, fw * 4);
        free(copy);
    }
    if (sdl_tex && tex_w > 0 && tex_h > 0) {
        SDL_Rect dst;
        View v;
        SDL_GetWindowSize(sdl_win, &cw, &ch);
        v = view_fit(tex_w, tex_h, cw, ch);
        dst.x = (int) v.left;
        dst.y = (int) v.top;
        dst.w = (int) ((float) tex_w * v.scale);
        dst.h = (int) ((float) tex_h * v.scale);
        SDL_SetRenderDrawColor(sdl_ren, 0, 0, 0, 255);
        SDL_RenderClear(sdl_ren);
        SDL_RenderCopy(sdl_ren, sdl_tex, NULL, &dst);
        SDL_RenderPresent(sdl_ren);
    }
}

static void *window_loop(void *arg)
{
    Uint32 flags = SDL_WINDOW_RESIZABLE | (visible_flag ? SDL_WINDOW_SHOWN : SDL_WINDOW_HIDDEN);
    const char *init_apk = getenv("ANDROID_INSTALL");
    (void) arg;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        pthread_mutex_lock(&ready_lock);
        ready_state = -1;
        pthread_cond_signal(&ready_cond);
        pthread_mutex_unlock(&ready_lock);
        return NULL;
    }
    sdl_win = SDL_CreateWindow(win_title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h, flags);
    if (!sdl_win) {
        SDL_Quit();
        pthread_mutex_lock(&ready_lock);
        ready_state = -1;
        pthread_cond_signal(&ready_cond);
        pthread_mutex_unlock(&ready_lock);
        return NULL;
    }
    SDL_SetWindowMinimumSize(sdl_win, 320, 320);
    sdl_ren = SDL_CreateRenderer(sdl_win, -1, SDL_RENDERER_ACCELERATED);
    if (!sdl_ren)
        sdl_ren = SDL_CreateRenderer(sdl_win, -1, SDL_RENDERER_SOFTWARE);
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
    {
        int cw = win_w, ch = win_h;
        SDL_GetWindowSize(sdl_win, &cw, &ch);
        pthread_mutex_lock(&state_lock);
        client_w = cw;
        client_h = ch;
        pthread_mutex_unlock(&state_lock);
    }
    pthread_mutex_lock(&ready_lock);
    ready_state = 1;
    pthread_cond_signal(&ready_cond);
    pthread_mutex_unlock(&ready_lock);

    if (init_apk && *init_apk)
        start_install(sdl_win, init_apk);

    for (;;) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                stop_all = 1;
                _exit(0);
            } else if (ev.type == SDL_WINDOWEVENT) {
                if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || ev.window.event == SDL_WINDOWEVENT_RESIZED) {
                    int cw = ev.window.data1;
                    int ch = ev.window.data2;
                    pthread_mutex_lock(&state_lock);
                    client_w = cw;
                    client_h = ch;
                    resize_due_ms = now_ms() + 300;
                    pthread_mutex_unlock(&state_lock);
                    if (redraw_cb)
                        redraw_cb();
                    present_frame();
                } else if (ev.window.event == SDL_WINDOWEVENT_EXPOSED) {
                    present_frame();
                }
            } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    mouse_down = 1;
                    last_mx = ev.button.x;
                    last_my = ev.button.y;
                    send_touch(last_mx, last_my, SWIN_PRESS);
                } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                    send_key_event(KEY_BACK, 1);
                } else if (ev.button.button == SDL_BUTTON_MIDDLE) {
                    send_key_event(KEY_HOMEPAGE, 1);
                }
            } else if (ev.type == SDL_MOUSEBUTTONUP) {
                if (ev.button.button == SDL_BUTTON_LEFT && mouse_down) {
                    mouse_down = 0;
                    last_mx = ev.button.x;
                    last_my = ev.button.y;
                    send_touch(last_mx, last_my, SWIN_RELEASE);
                } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                    send_key_event(KEY_BACK, 0);
                } else if (ev.button.button == SDL_BUTTON_MIDDLE) {
                    send_key_event(KEY_HOMEPAGE, 0);
                }
            } else if (ev.type == SDL_MOUSEMOTION) {
                last_mx = ev.motion.x;
                last_my = ev.motion.y;
                if (mouse_down)
                    send_touch(last_mx, last_my, SWIN_MOVE);
            } else if (ev.type == SDL_MOUSEWHEEL) {
                SDL_Keymod mod = SDL_GetModState();
                int step = 120;
                pthread_mutex_lock(&wheel_lock);
                wheel_x = last_mx;
                wheel_y = last_my;
                if (mod & KMOD_SHIFT)
                    wheel_dx += ev.wheel.y * step;
                else {
                    wheel_dx -= ev.wheel.x * step;
                    wheel_dy += ev.wheel.y * step;
                }
                pthread_cond_signal(&wheel_cond);
                pthread_mutex_unlock(&wheel_lock);
            } else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                int pressed = (ev.type == SDL_KEYDOWN);
                SDL_Keymod mod = SDL_GetModState();
                if (pressed && !ev.key.repeat &&
                    (ev.key.keysym.scancode == SDL_SCANCODE_F11 ||
                     (ev.key.keysym.scancode == SDL_SCANCODE_RETURN && (mod & KMOD_ALT)))) {
                    fullscreen_flag = !fullscreen_flag;
                    SDL_SetWindowFullscreen(sdl_win, fullscreen_flag ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                    continue;
                }
                if (pressed && !ev.key.repeat && ev.key.keysym.scancode == SDL_SCANCODE_S &&
                    (mod & KMOD_CTRL) && (mod & KMOD_SHIFT)) {
                    spawn_settings();
                    continue;
                }
                if (!ev.key.repeat || ev.key.keysym.scancode != SDL_SCANCODE_F12) {
                    int code = sdl_to_evdev(ev.key.keysym.scancode);
                    if (code)
                        send_key_event(code, pressed);
                }
            } else if (ev.type == SDL_DROPFILE) {
                if (ev.drop.file) {
                    start_install(sdl_win, ev.drop.file);
                    SDL_free(ev.drop.file);
                }
            }
        }
        {
            uint64_t due = 0;
            int cw = 0, ch = 0;
            pthread_mutex_lock(&state_lock);
            if (resize_due_ms && now_ms() >= resize_due_ms) {
                due = resize_due_ms;
                resize_due_ms = 0;
                cw = client_w;
                ch = client_h;
            }
            pthread_mutex_unlock(&state_lock);
            if (due) {
                save_screen_size(cw, ch);
                if (resized_cb)
                    resized_cb();
            }
        }
        present_frame();
        usleep(8000);
    }
    return NULL;
}

int swin_start(int pw, int ph, int ww, int wh, const wchar_t *title, int isVisible)
{
    pthread_t t_win, t_in, t_wheel, t_inst;
    panel_w = pw > 0 ? pw : 1280;
    panel_h = ph > 0 ? ph : 800;
    win_w = ww > 0 ? ww : panel_w;
    win_h = wh > 0 ? wh : panel_h;
    client_w = win_w;
    client_h = win_h;
    screen_w = panel_w;
    screen_h = panel_h;
    frame_right = panel_w;
    frame_bottom = panel_h;
    visible_flag = isVisible;
    if (title)
        wcstombs(win_title, title, sizeof(win_title) - 1);
    pthread_create(&t_in, NULL, input_server_thread, NULL);
    pthread_detach(t_in);
    pthread_create(&t_inst, NULL, install_server_thread, NULL);
    pthread_detach(t_inst);
    pthread_create(&t_wheel, NULL, wheel_thread, NULL);
    pthread_detach(t_wheel);
    if (pthread_create(&t_win, NULL, window_loop, NULL) != 0)
        return -1;
    pthread_detach(t_win);
    pthread_mutex_lock(&ready_lock);
    while (ready_state == 0)
        pthread_cond_wait(&ready_cond, &ready_lock);
    pthread_mutex_unlock(&ready_lock);
    return ready_state > 0 ? 0 : -1;
}

void swin_show(const uint32_t *rgba, int widthPx, int heightPx)
{
    size_t bytes;
    if (!rgba || widthPx <= 0 || heightPx <= 0)
        return;
    bytes = (size_t) widthPx * (size_t) heightPx * 4;
    pthread_mutex_lock(&frame_lock);
    if (!frame_buf || frame_w != widthPx || frame_h != heightPx) {
        free(frame_buf);
        frame_buf = (uint32_t *) malloc(bytes);
        frame_w = widthPx;
        frame_h = heightPx;
    }
    if (frame_buf) {
        memcpy(frame_buf, rgba, bytes);
        frame_dirty = 1;
    }
    pthread_mutex_unlock(&frame_lock);
}

int swin_save(const char *file_path)
{
    FILE *f;
    uint32_t *copy;
    int w, h, y, x;
    unsigned char hdr[54];
    size_t img_size;
    if (!file_path)
        return 0;
    pthread_mutex_lock(&frame_lock);
    if (!frame_buf || frame_w <= 0 || frame_h <= 0) {
        pthread_mutex_unlock(&frame_lock);
        return 0;
    }
    w = frame_w;
    h = frame_h;
    copy = (uint32_t *) malloc((size_t) w * (size_t) h * 4);
    if (copy)
        memcpy(copy, frame_buf, (size_t) w * (size_t) h * 4);
    pthread_mutex_unlock(&frame_lock);
    if (!copy)
        return 0;
    f = fopen(file_path, "wb");
    if (!f) {
        free(copy);
        return 0;
    }
    img_size = (size_t) w * (size_t) h * 4;
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B';
    hdr[1] = 'M';
    {
        uint32_t fsize = (uint32_t) (54 + img_size);
        uint32_t off = 54;
        uint32_t dib = 40;
        int32_t bw = w;
        int32_t bh = -h;
        uint16_t planes = 1;
        uint16_t bpp = 32;
        memcpy(hdr + 2, &fsize, 4);
        memcpy(hdr + 10, &off, 4);
        memcpy(hdr + 14, &dib, 4);
        memcpy(hdr + 18, &bw, 4);
        memcpy(hdr + 22, &bh, 4);
        memcpy(hdr + 26, &planes, 2);
        memcpy(hdr + 28, &bpp, 2);
    }
    fwrite(hdr, 1, 54, f);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t p = copy[y * w + x];
            unsigned char bgra[4] = { (unsigned char) ((p >> 16) & 0xff), (unsigned char) ((p >> 8) & 0xff),
                                      (unsigned char) (p & 0xff), (unsigned char) ((p >> 24) & 0xff) };
            fwrite(bgra, 1, 4, f);
        }
    }
    fclose(f);
    free(copy);
    return 1;
}

void *yp_window(void)
{
    return sdl_win;
}

void yp_set_redraw(void (*request)(void))
{
    redraw_cb = request;
}

void yp_set_resized(void (*notify)(void))
{
    resized_cb = notify;
}

void yp_client_size(int *width, int *height)
{
    pthread_mutex_lock(&state_lock);
    if (width) *width = client_w;
    if (height) *height = client_h;
    pthread_mutex_unlock(&state_lock);
}

void yp_set_screen(int width, int height, int direction, int left, int top, int right, int bottom)
{
    pthread_mutex_lock(&state_lock);
    screen_w = width > 0 ? width : panel_w;
    screen_h = height > 0 ? height : panel_h;
    screen_dir = direction;
    frame_left = left;
    frame_top = top;
    frame_right = right > left ? right : screen_w;
    frame_bottom = bottom > top ? bottom : screen_h;
    pthread_mutex_unlock(&state_lock);
}
