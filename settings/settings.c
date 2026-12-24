#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "../adb/paths.h"
#include "../adb/keys.h"

#define WINDOW_CLASS L"AndroidPortSettings"
#define PAGE_CLASS L"AndroidPortSettingsPage"
#define MODEM_PIPE "\\\\.\\pipe\\compat-socket_ops-modemd"
#define PAGES 5
#define MAX_KEYS 64
#define MAX_EVENTS 500
#define REFRESH_TIMER 1

enum {
    ID_TABS = 100, ID_MODEM_ON, ID_NAME, ID_CODE, ID_NETWORK, ID_SIGNAL, ID_ANSWER, ID_APPLY, ID_NUMBER, ID_CALL,
    ID_HANGUP, ID_ADB_ON, ID_COPY, ID_KEYS, ID_REVOKE, ID_HISTORY, ID_REFRESH, ID_CLEAR, ID_SHORTCUTS
};

static const int network_types[] = { 2, 3, 14 };
static const wchar_t *const network_names[] = { L"2G (EDGE)", L"3G (UMTS)", L"4G (LTE)" };
static const int signal_levels[] = { 31, 10, 6, 3, 0 };
static const wchar_t *const signal_names[] = { L"Excellent", L"Good", L"Fair", L"Weak", L"No signal" };

static HINSTANCE module;
static HWND window;
static HWND tabs;
static HWND pages[PAGES];
static HWND status_line;
static HFONT font;
static HFONT title_font;
static int dpi = 96;
static int key_lines[MAX_KEYS];
static FILETIME history_stamp;
static FILETIME keys_stamp;

static int scaled(int value)
{
    return MulDiv(value, dpi, 96);
}

static void image_file(char *out, size_t size, const char *relative)
{
    snprintf(out, size, "%s\\%s", image_root, relative);
}

static void make_folders(void)
{
    char path[PATH_LEN];
    image_file(path, sizeof(path), "data");
    CreateDirectoryA(path, NULL);
    image_file(path, sizeof(path), "data\\misc");
    CreateDirectoryA(path, NULL);
    image_file(path, sizeof(path), "data\\misc\\adb");
    CreateDirectoryA(path, NULL);
}

static void say(const wchar_t *text)
{
    SetWindowTextW(status_line, text);
}

static int send_modem(const char *text)
{
    HANDLE pipe = INVALID_HANDLE_VALUE;
    DWORD written = 0;
    int attempt, sent;
    for (attempt = 0; attempt < 5; attempt++) {
        pipe = CreateFileA(MODEM_PIPE, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY)
            break;
        WaitNamedPipeA(MODEM_PIPE, 1000);
    }
    if (pipe == INVALID_HANDLE_VALUE)
        return 0;
    sent = WriteFile(pipe, text, (DWORD) strlen(text), &written, NULL) && written == strlen(text);
    if (sent)
        FlushFileBuffers(pipe);
    CloseHandle(pipe);
    return sent;
}

static HWND add(HWND parent, const wchar_t *kind, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id)
{
    DWORD extended = !wcscmp(kind, L"EDIT") || !wcscmp(kind, L"LISTBOX") || !wcscmp(kind, WC_LISTVIEWW) ? WS_EX_CLIENTEDGE : 0;
    HWND control = CreateWindowExW(extended, kind, text, WS_CHILD | WS_VISIBLE | style, scaled(x), scaled(y), scaled(w),
                                   scaled(h), parent, (HMENU) (INT_PTR) id, module, NULL);
    SendMessageW(control, WM_SETFONT, (WPARAM) font, FALSE);
    return control;
}

static HWND control(int page, int id)
{
    return GetDlgItem(pages[page], id);
}

static void load_modem(void)
{
    char path[PATH_LEN], line[160];
    wchar_t wide[80];
    int enabled = 1, signal = 31, network = 3, answer = 5, i, pick;
    char name[64] = "Android", code[8] = "28699";
    FILE *f;
    image_file(path, sizeof(path), "data\\modem.conf");
    f = fopen(path, "rb");
    while (f && fgets(line, sizeof(line), f)) {
        char *value = strchr(line, '=');
        if (!value)
            continue;
        *value++ = 0;
        value[strcspn(value, "\r\n")] = 0;
        if (!strcmp(line, "enabled"))
            enabled = atoi(value);
        else if (!strcmp(line, "signal"))
            signal = atoi(value);
        else if (!strcmp(line, "network"))
            network = atoi(value);
        else if (!strcmp(line, "answer_after"))
            answer = atoi(value);
        else if (!strcmp(line, "operator") && *value)
            snprintf(name, sizeof(name), "%s", value);
        else if (!strcmp(line, "code") && *value)
            snprintf(code, sizeof(code), "%s", value);
    }
    if (f)
        fclose(f);
    CheckDlgButton(pages[0], ID_MODEM_ON, enabled ? BST_CHECKED : BST_UNCHECKED);
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 80);
    SetWindowTextW(control(0, ID_NAME), wide);
    MultiByteToWideChar(CP_UTF8, 0, code, -1, wide, 80);
    SetWindowTextW(control(0, ID_CODE), wide);
    for (i = 0, pick = 1; i < 3; i++) {
        if (network_types[i] == network)
            pick = i;
    }
    SendMessageW(control(0, ID_NETWORK), CB_SETCURSEL, pick, 0);
    for (i = 0, pick = 4; i < 5; i++) {
        if (signal >= signal_levels[i]) {
            pick = i;
            break;
        }
    }
    SendMessageW(control(0, ID_SIGNAL), CB_SETCURSEL, pick, 0);
    SetDlgItemInt(pages[0], ID_ANSWER, answer < 0 ? 0 : answer, FALSE);
}

static int save_modem(void)
{
    char path[PATH_LEN], temporary[PATH_LEN], name[192], code[16];
    wchar_t wide[80], digits[16];
    int network, signal, answer;
    BOOL ok = FALSE;
    FILE *f;
    GetWindowTextW(control(0, ID_NAME), wide, 40);
    if (!wide[0])
        wcscpy(wide, L"Android");
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, name, sizeof(name), NULL, NULL);
    name[strcspn(name, "\r\n")] = 0;
    GetWindowTextW(control(0, ID_CODE), digits, 16);
    WideCharToMultiByte(CP_UTF8, 0, digits, -1, code, sizeof(code), NULL, NULL);
    if (strlen(code) < 5 || strlen(code) > 6 || strspn(code, "0123456789") != strlen(code)) {
        say(L"Network code must be 5 or 6 digits.");
        return 0;
    }
    answer = (int) GetDlgItemInt(pages[0], ID_ANSWER, &ok, FALSE);
    if (!ok || answer > 600) {
        say(L"Answer time must be between 0 and 600 seconds.");
        return 0;
    }
    network = (int) SendMessageW(control(0, ID_NETWORK), CB_GETCURSEL, 0, 0);
    signal = (int) SendMessageW(control(0, ID_SIGNAL), CB_GETCURSEL, 0, 0);
    make_folders();
    image_file(path, sizeof(path), "data\\modem.conf");
    image_file(temporary, sizeof(temporary), "data\\modem.conf.new");
    f = fopen(temporary, "wb");
    if (!f) {
        say(L"The settings file could not be written.");
        return 0;
    }
    fprintf(f, "enabled=%d\noperator=%s\ncode=%s\nnetwork=%d\nsignal=%d\nanswer_after=%d\n",
            IsDlgButtonChecked(pages[0], ID_MODEM_ON) == BST_CHECKED, name, code,
            network_types[network < 0 ? 1 : network], signal_levels[signal < 0 ? 0 : signal], answer);
    fclose(f);
    if (!MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING)) {
        say(L"The settings file could not be written.");
        return 0;
    }
    say(send_modem("reload\n") ? L"Saved and applied." : L"Saved. It applies the next time Android starts.");
    return 1;
}

static void call_android(void)
{
    wchar_t wide[64];
    char number[64], line[96];
    int used = 0;
    const wchar_t *from;
    if (IsDlgButtonChecked(pages[0], ID_MODEM_ON) != BST_CHECKED) {
        say(L"The modem is off. Turn it on in the Modem tab first.");
        return;
    }
    GetWindowTextW(control(1, ID_NUMBER), wide, 64);
    for (from = wide; *from && used < 40; from++) {
        if (wcschr(L"0123456789+*#", *from))
            number[used++] = (char) *from;
    }
    number[used] = 0;
    if (!used) {
        say(L"Enter a phone number.");
        return;
    }
    snprintf(line, sizeof(line), "call %s\n", number);
    say(send_modem(line) ? L"Calling Android." : L"Android is not running.");
}

static int adb_enabled(void)
{
    char path[PATH_LEN];
    image_file(path, sizeof(path), "data\\misc\\adb\\disabled");
    return GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES;
}

static void set_adb(int enabled)
{
    char path[PATH_LEN];
    FILE *f;
    make_folders();
    image_file(path, sizeof(path), "data\\misc\\adb\\disabled");
    if (enabled) {
        DeleteFileA(path);
    } else {
        f = fopen(path, "wb");
        if (f)
            fclose(f);
    }
    CheckDlgButton(pages[2], ID_ADB_ON, adb_enabled() ? BST_CHECKED : BST_UNCHECKED);
    say(adb_enabled() ? L"ADB is on." : L"ADB is off. Open connections are closed.");
}

static int changed(const char *relative, FILETIME *stamp)
{
    char path[PATH_LEN];
    WIN32_FILE_ATTRIBUTE_DATA info;
    FILETIME now = { 0, 0 };
    image_file(path, sizeof(path), relative);
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &info))
        now = info.ftLastWriteTime;
    if (!CompareFileTime(&now, stamp))
        return 0;
    *stamp = now;
    return 1;
}

static void load_keys(void)
{
    HWND list = control(2, ID_KEYS);
    char path[PATH_LEN], line[2048], print[64], text[200];
    unsigned char blob[KEY_BLOB];
    wchar_t wide[200];
    int number = 0, count = 0;
    FILE *f;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    image_file(path, sizeof(path), "data\\misc\\adb\\adb_keys");
    f = fopen(path, "rb");
    while (f && count < MAX_KEYS && fgets(line, sizeof(line), f)) {
        char *owner = strchr(line, ' ');
        if (decode_key(line, blob) && fingerprint(blob, print, sizeof(print))) {
            if (owner)
                owner[strcspn(owner, "\r\n")] = 0;
            snprintf(text, sizeof(text), "%.80s   %s", owner ? owner + 1 : "unknown", print);
            MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, 200);
            SendMessageW(list, LB_ADDSTRING, 0, (LPARAM) wide);
            key_lines[count++] = number;
        }
        number++;
    }
    if (f)
        fclose(f);
    SendMessageW(list, LB_SETHORIZONTALEXTENT, scaled(640), 0);
    EnableWindow(control(2, ID_REVOKE), count > 0);
}

static void revoke_key(void)
{
    int pick = (int) SendMessageW(control(2, ID_KEYS), LB_GETCURSEL, 0, 0);
    char path[PATH_LEN], temporary[PATH_LEN], line[2048];
    int number = 0;
    FILE *from, *to;
    if (pick < 0 || pick >= MAX_KEYS) {
        say(L"Select a computer in the list first.");
        return;
    }
    if (MessageBoxW(window, L"Remove this computer's permission to use adb?", L"AndroidPort Settings",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return;
    image_file(path, sizeof(path), "data\\misc\\adb\\adb_keys");
    image_file(temporary, sizeof(temporary), "data\\misc\\adb\\adb_keys.new");
    from = fopen(path, "rb");
    to = from ? fopen(temporary, "wb") : NULL;
    while (to && fgets(line, sizeof(line), from)) {
        if (number++ != key_lines[pick])
            fputs(line, to);
    }
    if (from)
        fclose(from);
    if (to)
        fclose(to);
    say(to && MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING) ? L"Permission removed." : L"The key list could not be changed.");
    load_keys();
}

static void load_history(void)
{
    HWND list = control(2, ID_HISTORY);
    static char events[MAX_EVENTS][440];
    char path[PATH_LEN], line[440];
    wchar_t wide[440];
    int total = 0, i, shown;
    RECT area;
    FILE *f;
    image_file(path, sizeof(path), "data\\misc\\adb\\history.log");
    f = fopen(path, "rb");
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        strcpy(events[total++ % MAX_EVENTS], line);
    }
    if (f)
        fclose(f);
    shown = total < MAX_EVENTS ? total : MAX_EVENTS;
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    for (i = 0; i < shown; i++) {
        LVITEMW item;
        wchar_t *tab;
        MultiByteToWideChar(CP_UTF8, 0, events[(total - 1 - i) % MAX_EVENTS], -1, wide, 440);
        tab = wcschr(wide, L'\t');
        if (tab)
            *tab++ = 0;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = wide;
        SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM) &item);
        item.iSubItem = 1;
        item.pszText = tab ? tab : L"";
        SendMessageW(list, LVM_SETITEMTEXTW, i, (LPARAM) &item);
    }
    SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, LVSCW_AUTOSIZE);
    GetClientRect(list, &area);
    if ((int) SendMessageW(list, LVM_GETCOLUMNWIDTH, 1, 0) < area.right - scaled(130))
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, LVSCW_AUTOSIZE_USEHEADER);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, NULL, TRUE);
}

static void clear_history(void)
{
    char path[PATH_LEN];
    if (MessageBoxW(window, L"Delete the ADB history? This cannot be undone.", L"AndroidPort Settings",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    image_file(path, sizeof(path), "data\\misc\\adb\\history.log");
    DeleteFileA(path);
    image_file(path, sizeof(path), "data\\misc\\adb\\history.old");
    DeleteFileA(path);
    load_history();
    say(L"History cleared.");
}

static const wchar_t *connect_command(void)
{
    static wchar_t command[48];
    char value[16];
    int port = 5555;
    if (GetEnvironmentVariableA("ADBD_PORT", value, sizeof(value)) && atoi(value) > 0 && atoi(value) < 65536)
        port = atoi(value);
    _snwprintf(command, 47, L"adb connect 127.0.0.1:%d", port);
    return command;
}

static void copy_command(void)
{
    size_t size = (wcslen(connect_command()) + 1) * sizeof(wchar_t);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, size);
    void *text = block ? GlobalLock(block) : NULL;
    if (!text)
        return;
    memcpy(text, connect_command(), size);
    GlobalUnlock(block);
    if (OpenClipboard(window)) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, block)) {
            say(L"Copied.");
            block = NULL;
        }
        CloseClipboard();
    }
    if (block)
        GlobalFree(block);
}

static void build_modem(HWND page)
{
    HWND list;
    int i;
    add(page, L"BUTTON", L"Modem service (virtual phone network)", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 16, 400, 22, ID_MODEM_ON);
    add(page, L"STATIC", L"Operator name", 0, 16, 56, 190, 20, 0);
    add(page, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 212, 53, 200, 24, ID_NAME);
    add(page, L"STATIC", L"Network code (MCC + MNC)", 0, 16, 90, 190, 20, 0);
    add(page, L"EDIT", L"", ES_NUMBER | WS_TABSTOP, 212, 87, 100, 24, ID_CODE);
    SendDlgItemMessageW(page, ID_CODE, EM_SETLIMITTEXT, 6, 0);
    SendDlgItemMessageW(page, ID_NAME, EM_SETLIMITTEXT, 30, 0);
    add(page, L"STATIC", L"Network type", 0, 16, 124, 190, 20, 0);
    list = add(page, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 212, 121, 200, 200, ID_NETWORK);
    for (i = 0; i < 3; i++)
        SendMessageW(list, CB_ADDSTRING, 0, (LPARAM) network_names[i]);
    add(page, L"STATIC", L"Signal strength", 0, 16, 158, 190, 20, 0);
    list = add(page, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 212, 155, 200, 220, ID_SIGNAL);
    for (i = 0; i < 5; i++)
        SendMessageW(list, CB_ADDSTRING, 0, (LPARAM) signal_names[i]);
    add(page, L"STATIC", L"Outgoing calls are answered after", 0, 16, 192, 195, 20, 0);
    add(page, L"EDIT", L"", ES_NUMBER | WS_TABSTOP, 212, 189, 60, 24, ID_ANSWER);
    SendDlgItemMessageW(page, ID_ANSWER, EM_SETLIMITTEXT, 3, 0);
    add(page, L"STATIC", L"seconds (0 = never)", 0, 280, 192, 140, 20, 0);
    add(page, L"BUTTON", L"Apply", BS_PUSHBUTTON | WS_TABSTOP, 212, 232, 100, 28, ID_APPLY);
}

static void build_calls(HWND page)
{
    add(page, L"STATIC", L"Call this Android from a virtual phone. Calls ring and can be answered, but carry no voice.", 0,
        16, 16, 420, 36, 0);
    add(page, L"STATIC", L"Caller number", 0, 16, 68, 100, 20, 0);
    add(page, L"EDIT", L"05550000000", ES_AUTOHSCROLL | WS_TABSTOP, 122, 65, 200, 24, ID_NUMBER);
    SendDlgItemMessageW(page, ID_NUMBER, EM_SETLIMITTEXT, 40, 0);
    add(page, L"BUTTON", L"Call Android", BS_PUSHBUTTON | WS_TABSTOP, 122, 104, 110, 28, ID_CALL);
    add(page, L"BUTTON", L"Hang up", BS_PUSHBUTTON | WS_TABSTOP, 240, 104, 82, 28, ID_HANGUP);
}

static void build_adb(HWND page)
{
    HWND list;
    LVCOLUMNW column;
    add(page, L"BUTTON", L"ADB debugging (this computer only)", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 12, 400, 22, ID_ADB_ON);
    add(page, L"EDIT", connect_command(), ES_READONLY | ES_AUTOHSCROLL, 16, 40, 320, 24, 0);
    add(page, L"BUTTON", L"Copy", BS_PUSHBUTTON | WS_TABSTOP, 344, 39, 92, 26, ID_COPY);
    add(page, L"STATIC", L"Allowed computers", 0, 16, 74, 200, 18, 0);
    add(page, L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_HSCROLL | LBS_NOINTEGRALHEIGHT | WS_TABSTOP, 16, 94, 320, 62, ID_KEYS);
    add(page, L"BUTTON", L"Revoke", BS_PUSHBUTTON | WS_TABSTOP, 344, 93, 92, 26, ID_REVOKE);
    add(page, L"STATIC", L"History", 0, 16, 166, 200, 18, 0);
    list = add(page, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER | WS_TABSTOP, 16, 186, 420, 150, ID_HISTORY);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    memset(&column, 0, sizeof(column));
    column.mask = LVCF_TEXT | LVCF_WIDTH;
    column.cx = scaled(130);
    column.pszText = L"Time";
    SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM) &column);
    column.cx = scaled(260);
    column.pszText = L"Event";
    SendMessageW(list, LVM_INSERTCOLUMNW, 1, (LPARAM) &column);
    add(page, L"BUTTON", L"Refresh", BS_PUSHBUTTON | WS_TABSTOP, 248, 342, 92, 26, ID_REFRESH);
    add(page, L"BUTTON", L"Clear history", BS_PUSHBUTTON | WS_TABSTOP, 344, 342, 92, 26, ID_CLEAR);
}

static void build_shortcuts(HWND page)
{
    static const wchar_t *const rows[][2] = {
        { L"Esc or right click", L"Back" },
        { L"F1 or middle click", L"Home" },
        { L"F2", L"Menu" },
        { L"F3", L"Recent apps" },
        { L"F4", L"Search" },
        { L"F9", L"Volume down" },
        { L"F10", L"Volume up" },
        { L"F12", L"Power button" },
        { L"F11 or Alt+Enter", L"Full screen" },
        { L"Mouse wheel", L"Scroll" },
        { L"Shift + mouse wheel", L"Scroll sideways" },
        { L"Drop an APK on the window", L"Install the app" },
        { L"Ctrl+Shift+S", L"Open these settings" },
        { L"Alt+F4", L"Close Android" }
    };
    HWND list = add(page, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER | WS_TABSTOP, 16, 16, 420, 326,
                    ID_SHORTCUTS);
    LVCOLUMNW column;
    int i;
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    memset(&column, 0, sizeof(column));
    column.mask = LVCF_TEXT | LVCF_WIDTH;
    column.cx = scaled(200);
    column.pszText = L"Key or action";
    SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM) &column);
    column.pszText = L"What it does";
    SendMessageW(list, LVM_INSERTCOLUMNW, 1, (LPARAM) &column);
    for (i = 0; i < (int) (sizeof(rows) / sizeof(rows[0])); i++) {
        LVITEMW item;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = (wchar_t *) rows[i][0];
        SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM) &item);
        item.iSubItem = 1;
        item.pszText = (wchar_t *) rows[i][1];
        SendMessageW(list, LVM_SETITEMTEXTW, i, (LPARAM) &item);
    }
    SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, LVSCW_AUTOSIZE_USEHEADER);
    add(page, L"STATIC", L"On some laptops the F keys need the Fn key.", 0, 16, 350, 420, 18, 0);
}

static void build_about(HWND page)
{
    HWND picture = add(page, L"STATIC", L"", SS_ICON | SS_REALSIZEIMAGE, 190, 40, 72, 72, 0);
    HWND title;
    SendMessageW(picture, STM_SETICON,
                 (WPARAM) LoadImageW(module, MAKEINTRESOURCEW(1), IMAGE_ICON, scaled(72), scaled(72), LR_DEFAULTCOLOR), 0);
    title = add(page, L"STATIC", L"AndroidPort", SS_CENTER, 16, 128, 420, 34, 0);
    SendMessageW(title, WM_SETFONT, (WPARAM) title_font, FALSE);
    add(page, L"STATIC", L"Made by aliysnm with love", SS_CENTER, 16, 178, 420, 22, 0);
    add(page, L"STATIC", L"Artificial intelligence was used, partially or fully, in writing this application.",
        SS_CENTER, 36, 210, 380, 44, 0);
}

static void show_page(int index)
{
    int i;
    for (i = 0; i < PAGES; i++)
        ShowWindow(pages[i], i == index ? SW_SHOW : SW_HIDE);
    say(L"");
    if (index == 2) {
        CheckDlgButton(pages[2], ID_ADB_ON, adb_enabled() ? BST_CHECKED : BST_UNCHECKED);
        load_keys();
        load_history();
    }
}

static void command(int id, int code)
{
    if (code != BN_CLICKED)
        return;
    switch (id) {
    case ID_MODEM_ON:
        if (!save_modem())
            load_modem();
        break;
    case ID_APPLY:
        save_modem();
        break;
    case ID_CALL:
        call_android();
        break;
    case ID_HANGUP:
        say(send_modem("hangup\n") ? L"Hung up." : L"Android is not running.");
        break;
    case ID_ADB_ON:
        set_adb(IsDlgButtonChecked(pages[2], ID_ADB_ON) == BST_CHECKED);
        break;
    case ID_COPY:
        copy_command();
        break;
    case ID_REVOKE:
        revoke_key();
        break;
    case ID_REFRESH:
        load_keys();
        load_history();
        break;
    case ID_CLEAR:
        clear_history();
        break;
    }
}

static LRESULT CALLBACK page_proc(HWND page, UINT message, WPARAM wide, LPARAM extra)
{
    switch (message) {
    case WM_COMMAND:
        command(LOWORD(wide), HIWORD(wide));
        return 0;
    case WM_CTLCOLORSTATIC:
        if (GetDlgCtrlID((HWND) extra) == 0 || GetDlgCtrlID((HWND) extra) == ID_MODEM_ON
            || GetDlgCtrlID((HWND) extra) == ID_ADB_ON) {
            SetBkColor((HDC) wide, GetSysColor(COLOR_WINDOW));
            return (LRESULT) GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    }
    return DefWindowProcW(page, message, wide, extra);
}

static void build(HWND owner)
{
    static const wchar_t *const names[PAGES] = { L"Modem", L"Calls", L"ADB", L"Shortcuts", L"About" };
    static void (*const builders[PAGES])(HWND) = { build_modem, build_calls, build_adb, build_shortcuts, build_about };
    RECT area;
    TCITEMW item;
    int i;
    tabs = add(owner, WC_TABCONTROLW, L"", WS_CLIPSIBLINGS | WS_TABSTOP, 8, 8, 460, 408, ID_TABS);
    for (i = 0; i < PAGES; i++) {
        memset(&item, 0, sizeof(item));
        item.mask = TCIF_TEXT;
        item.pszText = (wchar_t *) names[i];
        SendMessageW(tabs, TCM_INSERTITEMW, i, (LPARAM) &item);
    }
    GetWindowRect(tabs, &area);
    MapWindowPoints(NULL, owner, (POINT *) &area, 2);
    TabCtrl_AdjustRect(tabs, FALSE, &area);
    for (i = 0; i < PAGES; i++) {
        pages[i] = CreateWindowExW(WS_EX_CONTROLPARENT, PAGE_CLASS, L"", WS_CHILD, area.left, area.top,
                                   area.right - area.left, area.bottom - area.top, owner, NULL, module, NULL);
        SetWindowPos(pages[i], HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        builders[i](pages[i]);
    }
    status_line = add(owner, L"STATIC", L"", 0, 12, 424, 452, 20, 0);
    load_modem();
    show_page(0);
}

static LRESULT CALLBACK window_proc(HWND owner, UINT message, WPARAM wide, LPARAM extra)
{
    switch (message) {
    case WM_CREATE:
        window = owner;
        build(owner);
        SetTimer(owner, REFRESH_TIMER, 1500, NULL);
        return 0;
    case WM_NOTIFY:
        if (((NMHDR *) extra)->idFrom == ID_TABS && ((NMHDR *) extra)->code == (UINT) TCN_SELCHANGE)
            show_page(TabCtrl_GetCurSel(tabs));
        return 0;
    case WM_TIMER:
        if (IsWindowVisible(pages[2])) {
            if (changed("data\\misc\\adb\\history.log", &history_stamp))
                load_history();
            if (changed("data\\misc\\adb\\adb_keys", &keys_stamp))
                load_keys();
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(owner, message, wide, extra);
}

static void use_modern_controls(HINSTANCE instance)
{
    typedef BOOL (WINAPI *Initialize)(const INITCOMMONCONTROLSEX *);
    INITCOMMONCONTROLSEX common = { sizeof(common), ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    wchar_t path[MAX_PATH];
    ACTCTXW context;
    ULONG_PTR cookie;
    HANDLE handle;
    HMODULE library;
    Initialize initialize;
    if (GetModuleFileNameW(instance, path, MAX_PATH)) {
        memset(&context, 0, sizeof(context));
        context.cbSize = sizeof(context);
        context.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
        context.lpSource = path;
        context.lpResourceName = MAKEINTRESOURCEW(2);
        handle = CreateActCtxW(&context);
        if (handle != INVALID_HANDLE_VALUE)
            ActivateActCtx(handle, &cookie);
    }
    library = LoadLibraryW(L"comctl32.dll");
    initialize = library ? (Initialize) (void *) GetProcAddress(library, "InitCommonControlsEx") : NULL;
    if (initialize)
        initialize(&common);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR arguments, int show)
{
    NONCLIENTMETRICSW metrics;
    WNDCLASSW kind;
    RECT frame;
    MSG message;
    HDC screen;
    HWND existing;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    (void) previous;
    (void) arguments;
    existing = FindWindowW(WINDOW_CLASS, NULL);
    if (existing) {
        ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return 0;
    }
    module = instance;
    init_paths();
    SetProcessDPIAware();
    screen = GetDC(NULL);
    dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(NULL, screen);
    use_modern_controls(instance);
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    font = CreateFontIndirectW(&metrics.lfMessageFont);
    metrics.lfMessageFont.lfHeight = metrics.lfMessageFont.lfHeight * 2;
    metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
    title_font = CreateFontIndirectW(&metrics.lfMessageFont);
    memset(&kind, 0, sizeof(kind));
    kind.lpfnWndProc = page_proc;
    kind.hInstance = instance;
    kind.hCursor = LoadCursor(NULL, IDC_ARROW);
    kind.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    kind.lpszClassName = PAGE_CLASS;
    RegisterClassW(&kind);
    kind.lpfnWndProc = window_proc;
    kind.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    kind.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    kind.lpszClassName = WINDOW_CLASS;
    RegisterClassW(&kind);
    SetRect(&frame, 0, 0, scaled(476), scaled(452));
    AdjustWindowRect(&frame, style, FALSE);
    if (!CreateWindowExW(0, WINDOW_CLASS, L"AndroidPort Settings", style, CW_USEDEFAULT, CW_USEDEFAULT,
                         frame.right - frame.left, frame.bottom - frame.top, NULL, NULL, instance, NULL))
        return 1;
    ShowWindow(window, show);
    SetForegroundWindow(window);
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return 0;
}
