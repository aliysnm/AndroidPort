#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "../adb/paths.h"
#include "../adb/keys.h"

#define MAX_KEYS 64
#define MAX_EVENTS 500

static const int network_types[] = { 2, 3, 14 };
static const char *const network_names[] = { "2G (EDGE)", "3G (UMTS)", "4G (LTE)" };
static const int signal_levels[] = { 31, 10, 6, 3, 0 };
static const char *const signal_names[] = { "Excellent", "Good", "Fair", "Weak", "No signal" };

static GtkWidget *main_window;
static GtkWidget *notebook;
static GtkWidget *status_label;
static GtkWidget *chk_modem;
static GtkWidget *ent_operator;
static GtkWidget *ent_code;
static GtkWidget *cmb_network;
static GtkWidget *cmb_signal;
static GtkWidget *ent_answer;
static GtkWidget *ent_caller;
static GtkWidget *chk_adb;
static GtkWidget *ent_connect;
static GtkListStore *store_keys;
static GtkWidget *tree_keys;
static GtkWidget *btn_revoke;
static GtkListStore *store_history;
static int key_lines[MAX_KEYS];
static time_t history_mtime = 0;
static time_t keys_mtime = 0;
static int loading_ui = 0;

static void image_file(char *out, size_t size, const char *relative)
{
    snprintf(out, size, "%s/%s", image_root, relative);
}

static void make_folders(void)
{
    char path[PATH_LEN];
    image_file(path, sizeof(path), "data");
    mkdir(path, 0755);
    image_file(path, sizeof(path), "data/misc");
    mkdir(path, 0755);
    image_file(path, sizeof(path), "data/misc/adb");
    mkdir(path, 0755);
}

static void say(const char *text)
{
    if (status_label)
        gtk_label_set_text(GTK_LABEL(status_label), text ? text : "");
}

static int send_modem(const char *text)
{
    const char *rt = getenv("ANDROIDPORT_RUNTIME");
    struct sockaddr_un addr;
    int sock;
    size_t len = strlen(text);
    int ok = 0;
    if (!rt || !*rt)
        rt = "/tmp/androidport";
    sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sock < 0)
        return 0;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/socket/modemd", rt);
    if (connect(sock, (struct sockaddr *) &addr, sizeof(addr)) == 0)
        ok = (send(sock, text, len, MSG_NOSIGNAL) == (ssize_t) len);
    close(sock);
    return ok;
}

static void load_modem(void)
{
    char path[PATH_LEN], line[160];
    int enabled = 1, signal_val = 31, network = 3, answer = 5, i, pick;
    char name[64] = "Android", code[8] = "28699", ans_str[16];
    FILE *f;
    loading_ui = 1;
    image_file(path, sizeof(path), "data/modem.conf");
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
            signal_val = atoi(value);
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
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_modem), enabled != 0);
    gtk_entry_set_text(GTK_ENTRY(ent_operator), name);
    gtk_entry_set_text(GTK_ENTRY(ent_code), code);
    for (i = 0, pick = 1; i < 3; i++) {
        if (network_types[i] == network)
            pick = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(cmb_network), pick);
    for (i = 0, pick = 4; i < 5; i++) {
        if (signal_val >= signal_levels[i]) {
            pick = i;
            break;
        }
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(cmb_signal), pick);
    snprintf(ans_str, sizeof(ans_str), "%d", answer < 0 ? 0 : answer);
    gtk_entry_set_text(GTK_ENTRY(ent_answer), ans_str);
    loading_ui = 0;
}

static int save_modem(void)
{
    char path[PATH_LEN], temporary[PATH_LEN], name[192], code[16];
    const char *raw_name = gtk_entry_get_text(GTK_ENTRY(ent_operator));
    const char *raw_code = gtk_entry_get_text(GTK_ENTRY(ent_code));
    const char *raw_ans = gtk_entry_get_text(GTK_ENTRY(ent_answer));
    char *endp = NULL;
    long answer;
    int network, signal_val;
    FILE *f;
    snprintf(name, sizeof(name), "%s", (raw_name && *raw_name) ? raw_name : "Android");
    name[strcspn(name, "\r\n")] = 0;
    snprintf(code, sizeof(code), "%s", raw_code ? raw_code : "");
    if (strlen(code) < 5 || strlen(code) > 6 || strspn(code, "0123456789") != strlen(code)) {
        say("Network code must be 5 or 6 digits.");
        return 0;
    }
    if (!raw_ans || !*raw_ans) {
        say("Answer time must be between 0 and 600 seconds.");
        return 0;
    }
    answer = strtol(raw_ans, &endp, 10);
    if (!endp || *endp != 0 || answer < 0 || answer > 600) {
        say("Answer time must be between 0 and 600 seconds.");
        return 0;
    }
    network = gtk_combo_box_get_active(GTK_COMBO_BOX(cmb_network));
    signal_val = gtk_combo_box_get_active(GTK_COMBO_BOX(cmb_signal));
    make_folders();
    image_file(path, sizeof(path), "data/modem.conf");
    image_file(temporary, sizeof(temporary), "data/modem.conf.new");
    f = fopen(temporary, "wb");
    if (!f) {
        say("The settings file could not be written.");
        return 0;
    }
    fprintf(f, "enabled=%d\noperator=%s\ncode=%s\nnetwork=%d\nsignal=%d\nanswer_after=%ld\n",
            gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_modem)) ? 1 : 0, name, code,
            network_types[network < 0 ? 1 : network], signal_levels[signal_val < 0 ? 0 : signal_val], answer);
    fclose(f);
    if (rename(temporary, path) != 0) {
        say("The settings file could not be written.");
        return 0;
    }
    say(send_modem("reload\n") ? "Saved and applied." : "Saved. It applies the next time Android starts.");
    return 1;
}

static int adb_enabled(void)
{
    char path[PATH_LEN];
    image_file(path, sizeof(path), "data/misc/adb/disabled");
    return access(path, F_OK) != 0;
}

static void set_adb(int enabled)
{
    char path[PATH_LEN];
    FILE *f;
    make_folders();
    image_file(path, sizeof(path), "data/misc/adb/disabled");
    if (enabled) {
        unlink(path);
    } else {
        f = fopen(path, "wb");
        if (f)
            fclose(f);
    }
    loading_ui = 1;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_adb), adb_enabled() != 0);
    loading_ui = 0;
    say(adb_enabled() ? "ADB is on." : "ADB is off. Open connections are closed.");
}

static int file_changed(const char *relative, time_t *stamp)
{
    char path[PATH_LEN];
    struct stat st;
    time_t now = 0;
    image_file(path, sizeof(path), relative);
    if (stat(path, &st) == 0)
        now = st.st_mtime;
    if (now == *stamp)
        return 0;
    *stamp = now;
    return 1;
}

static void load_keys(void)
{
    char path[PATH_LEN], line[2048], print[64], text[200];
    unsigned char blob[KEY_BLOB];
    int number = 0, count = 0;
    FILE *f;
    gtk_list_store_clear(store_keys);
    image_file(path, sizeof(path), "data/misc/adb/adb_keys");
    f = fopen(path, "rb");
    while (f && count < MAX_KEYS && fgets(line, sizeof(line), f)) {
        char *owner = strchr(line, ' ');
        if (decode_key(line, blob) && fingerprint(blob, print, sizeof(print))) {
            GtkTreeIter iter;
            if (owner)
                owner[strcspn(owner, "\r\n")] = 0;
            snprintf(text, sizeof(text), "%.80s   %s", owner ? owner + 1 : "unknown", print);
            gtk_list_store_append(store_keys, &iter);
            gtk_list_store_set(store_keys, &iter, 0, text, 1, count, -1);
            key_lines[count++] = number;
        }
        number++;
    }
    if (f)
        fclose(f);
    gtk_widget_set_sensitive(btn_revoke, count > 0);
}

static void load_history(void)
{
    static char events[MAX_EVENTS][440];
    char path[PATH_LEN], line[440];
    int total = 0, i, shown;
    FILE *f;
    image_file(path, sizeof(path), "data/misc/adb/history.log");
    f = fopen(path, "rb");
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        snprintf(events[total++ % MAX_EVENTS], sizeof(events[0]), "%s", line);
    }
    if (f)
        fclose(f);
    shown = total < MAX_EVENTS ? total : MAX_EVENTS;
    gtk_list_store_clear(store_history);
    for (i = 0; i < shown; i++) {
        char row[440];
        char *tab;
        GtkTreeIter iter;
        snprintf(row, sizeof(row), "%s", events[(total - 1 - i) % MAX_EVENTS]);
        tab = strchr(row, '\t');
        if (tab)
            *tab++ = 0;
        gtk_list_store_append(store_history, &iter);
        gtk_list_store_set(store_history, &iter, 0, row, 1, tab ? tab : "", -1);
    }
}

static const char *connect_command(void)
{
    static char command[64];
    const char *v = getenv("ADBD_PORT");
    int port = 5555;
    if (v && atoi(v) > 0 && atoi(v) < 65536)
        port = atoi(v);
    snprintf(command, sizeof(command), "adb connect 127.0.0.1:%d", port);
    return command;
}

static void on_modem_toggle(GtkToggleButton *btn, gpointer data)
{
    (void) btn;
    (void) data;
    if (loading_ui)
        return;
    if (!save_modem())
        load_modem();
}

static void on_apply(GtkButton *btn, gpointer data)
{
    (void) btn;
    (void) data;
    save_modem();
}

static void on_call(GtkButton *btn, gpointer data)
{
    const char *raw = gtk_entry_get_text(GTK_ENTRY(ent_caller));
    char number[64], line[96];
    int used = 0;
    const char *p;
    (void) btn;
    (void) data;
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_modem))) {
        say("The modem is off. Turn it on in the Modem tab first.");
        return;
    }
    for (p = raw ? raw : ""; *p && used < 40; p++) {
        if (strchr("0123456789+*#", *p))
            number[used++] = *p;
    }
    number[used] = 0;
    if (!used) {
        say("Enter a phone number.");
        return;
    }
    snprintf(line, sizeof(line), "call %s\n", number);
    say(send_modem(line) ? "Calling Android." : "Android is not running.");
}

static void on_hangup(GtkButton *btn, gpointer data)
{
    (void) btn;
    (void) data;
    say(send_modem("hangup\n") ? "Hung up." : "Android is not running.");
}

static void on_adb_toggle(GtkToggleButton *btn, gpointer data)
{
    (void) data;
    if (loading_ui)
        return;
    set_adb(gtk_toggle_button_get_active(btn) ? 1 : 0);
}

static void on_copy(GtkButton *btn, gpointer data)
{
    GtkClipboard *cb;
    (void) btn;
    (void) data;
    cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, connect_command(), -1);
    say("Copied.");
}

static void on_revoke(GtkButton *btn, gpointer data)
{
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree_keys));
    GtkTreeModel *model;
    GtkTreeIter iter;
    int pick = -1;
    GtkWidget *dlg;
    int resp;
    char path[PATH_LEN], temporary[PATH_LEN], line[2048];
    int number = 0;
    FILE *from, *to;
    (void) btn;
    (void) data;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) {
        say("Select a computer in the list first.");
        return;
    }
    gtk_tree_model_get(model, &iter, 1, &pick, -1);
    if (pick < 0 || pick >= MAX_KEYS)
        return;
    dlg = gtk_message_dialog_new(GTK_WINDOW(main_window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
                                 "Remove this computer's permission to use adb?");
    resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (resp != GTK_RESPONSE_YES)
        return;
    image_file(path, sizeof(path), "data/misc/adb/adb_keys");
    image_file(temporary, sizeof(temporary), "data/misc/adb/adb_keys.new");
    from = fopen(path, "rb");
    to = from ? fopen(temporary, "wb") : NULL;
    while (to && fgets(line, sizeof(line), from)) {
        if (number++ != key_lines[pick])
            fputs(line, to);
    }
    if (from) fclose(from);
    if (to) fclose(to);
    say(to && rename(temporary, path) == 0 ? "Permission removed." : "The key list could not be changed.");
    load_keys();
}

static void on_refresh(GtkButton *btn, gpointer data)
{
    (void) btn;
    (void) data;
    load_keys();
    load_history();
}

static void on_clear_history(GtkButton *btn, gpointer data)
{
    GtkWidget *dlg;
    int resp;
    char path[PATH_LEN];
    (void) btn;
    (void) data;
    dlg = gtk_message_dialog_new(GTK_WINDOW(main_window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_YES_NO,
                                 "Delete the ADB history? This cannot be undone.");
    resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (resp != GTK_RESPONSE_YES)
        return;
    image_file(path, sizeof(path), "data/misc/adb/history.log");
    unlink(path);
    image_file(path, sizeof(path), "data/misc/adb/history.old");
    unlink(path);
    load_history();
    say("History cleared.");
}

static void on_page_switch(GtkNotebook *nb, GtkWidget *page, guint idx, gpointer data)
{
    (void) nb;
    (void) page;
    (void) data;
    say("");
    if (idx == 2) {
        loading_ui = 1;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_adb), adb_enabled() != 0);
        loading_ui = 0;
        load_keys();
        load_history();
    }
}

static gboolean on_timer(gpointer data)
{
    (void) data;
    if (gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook)) == 2) {
        if (file_changed("data/misc/adb/history.log", &history_mtime))
            load_history();
        if (file_changed("data/misc/adb/adb_keys", &keys_mtime))
            load_keys();
    }
    return TRUE;
}

static GtkWidget *build_modem_page(void)
{
    GtkWidget *grid = gtk_grid_new();
    GtkWidget *btn;
    int i;
    gtk_container_set_border_width(GTK_CONTAINER(grid), 14);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);

    chk_modem = gtk_check_button_new_with_label("Modem service (virtual phone network)");
    g_signal_connect(chk_modem, "toggled", G_CALLBACK(on_modem_toggle), NULL);
    gtk_grid_attach(GTK_GRID(grid), chk_modem, 0, 0, 3, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Operator name"), 0, 1, 1, 1);
    ent_operator = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(ent_operator), 30);
    gtk_grid_attach(GTK_GRID(grid), ent_operator, 1, 1, 2, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Network code (MCC + MNC)"), 0, 2, 1, 1);
    ent_code = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(ent_code), 6);
    gtk_grid_attach(GTK_GRID(grid), ent_code, 1, 2, 1, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Network type"), 0, 3, 1, 1);
    cmb_network = gtk_combo_box_text_new();
    for (i = 0; i < 3; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_network), network_names[i]);
    gtk_grid_attach(GTK_GRID(grid), cmb_network, 1, 3, 2, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Signal strength"), 0, 4, 1, 1);
    cmb_signal = gtk_combo_box_text_new();
    for (i = 0; i < 5; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_signal), signal_names[i]);
    gtk_grid_attach(GTK_GRID(grid), cmb_signal, 1, 4, 2, 1);

    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Outgoing calls are answered after"), 0, 5, 1, 1);
    ent_answer = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(ent_answer), 3);
    gtk_entry_set_width_chars(GTK_ENTRY(ent_answer), 6);
    gtk_grid_attach(GTK_GRID(grid), ent_answer, 1, 5, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("seconds (0 = never)"), 2, 5, 1, 1);

    btn = gtk_button_new_with_label("Apply");
    g_signal_connect(btn, "clicked", G_CALLBACK(on_apply), NULL);
    gtk_grid_attach(GTK_GRID(grid), btn, 1, 6, 1, 1);
    return grid;
}

static GtkWidget *build_calls_page(void)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *lbl = gtk_label_new("Call this Android from a virtual phone. Calls ring and can be answered, but carry no voice.");
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *b_call = gtk_button_new_with_label("Call Android");
    GtkWidget *b_hang = gtk_button_new_with_label("Hang up");
    gtk_container_set_border_width(GTK_CONTAINER(box), 14);
    gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    ent_caller = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(ent_caller), 40);
    gtk_entry_set_text(GTK_ENTRY(ent_caller), "05550000000");
    gtk_box_pack_start(GTK_BOX(row), gtk_label_new("Caller number"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), ent_caller, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    g_signal_connect(b_call, "clicked", G_CALLBACK(on_call), NULL);
    g_signal_connect(b_hang, "clicked", G_CALLBACK(on_hangup), NULL);
    gtk_box_pack_start(GTK_BOX(btns), b_call, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), b_hang, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btns, FALSE, FALSE, 0);
    return box;
}

static GtkWidget *build_adb_page(void)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *row_cmd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *row_keys = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *row_btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *btn_copy = gtk_button_new_with_label("Copy");
    GtkWidget *btn_ref = gtk_button_new_with_label("Refresh");
    GtkWidget *btn_clr = gtk_button_new_with_label("Clear history");
    GtkWidget *sw_keys = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *sw_hist = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *tree_hist;
    GtkCellRenderer *r1, *r2, *r3;
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);

    chk_adb = gtk_check_button_new_with_label("ADB debugging (this computer only)");
    g_signal_connect(chk_adb, "toggled", G_CALLBACK(on_adb_toggle), NULL);
    gtk_box_pack_start(GTK_BOX(box), chk_adb, FALSE, FALSE, 0);

    ent_connect = gtk_entry_new();
    gtk_editable_set_editable(GTK_EDITABLE(ent_connect), FALSE);
    gtk_entry_set_text(GTK_ENTRY(ent_connect), connect_command());
    g_signal_connect(btn_copy, "clicked", G_CALLBACK(on_copy), NULL);
    gtk_box_pack_start(GTK_BOX(row_cmd), ent_connect, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row_cmd), btn_copy, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row_cmd, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Allowed computers"), FALSE, FALSE, 0);
    store_keys = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_INT);
    tree_keys = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store_keys));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(tree_keys), FALSE);
    r1 = gtk_cell_renderer_text_new();
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree_keys), gtk_tree_view_column_new_with_attributes("", r1, "text", 0, NULL));
    gtk_widget_set_size_request(sw_keys, -1, 70);
    gtk_container_add(GTK_CONTAINER(sw_keys), tree_keys);
    btn_revoke = gtk_button_new_with_label("Revoke");
    g_signal_connect(btn_revoke, "clicked", G_CALLBACK(on_revoke), NULL);
    gtk_box_pack_start(GTK_BOX(row_keys), sw_keys, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row_keys), btn_revoke, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row_keys, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("History"), FALSE, FALSE, 0);
    store_history = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    tree_hist = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store_history));
    r2 = gtk_cell_renderer_text_new();
    r3 = gtk_cell_renderer_text_new();
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree_hist), gtk_tree_view_column_new_with_attributes("Time", r2, "text", 0, NULL));
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree_hist), gtk_tree_view_column_new_with_attributes("Event", r3, "text", 1, NULL));
    gtk_container_add(GTK_CONTAINER(sw_hist), tree_hist);
    gtk_box_pack_start(GTK_BOX(box), sw_hist, TRUE, TRUE, 0);

    g_signal_connect(btn_ref, "clicked", G_CALLBACK(on_refresh), NULL);
    g_signal_connect(btn_clr, "clicked", G_CALLBACK(on_clear_history), NULL);
    gtk_box_pack_end(GTK_BOX(row_btns), btn_clr, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(row_btns), btn_ref, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row_btns, FALSE, FALSE, 0);
    return box;
}

static GtkWidget *build_shortcuts_page(void)
{
    static const char *const rows[][2] = {
        { "Esc or right click", "Back" },
        { "F1 or middle click", "Home" },
        { "F2", "Menu" },
        { "F3", "Recent apps" },
        { "F4", "Search" },
        { "F9", "Volume down" },
        { "F10", "Volume up" },
        { "F12", "Power button" },
        { "F11 or Alt+Enter", "Full screen" },
        { "Mouse wheel", "Scroll" },
        { "Shift + mouse wheel", "Scroll sideways" },
        { "Drop an APK on the window", "Install the app" },
        { "Ctrl+Shift+S", "Open these settings" },
        { "Alt+F4", "Close Android" }
    };
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    GtkListStore *store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget *tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    GtkCellRenderer *r1 = gtk_cell_renderer_text_new();
    GtkCellRenderer *r2 = gtk_cell_renderer_text_new();
    size_t i;
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), gtk_tree_view_column_new_with_attributes("Key or action", r1, "text", 0, NULL));
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), gtk_tree_view_column_new_with_attributes("What it does", r2, "text", 1, NULL));
    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        GtkTreeIter iter;
        gtk_list_store_append(store, &iter);
        gtk_list_store_set(store, &iter, 0, rows[i][0], 1, rows[i][1], -1);
    }
    gtk_container_add(GTK_CONTAINER(sw), tree);
    gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("On some laptops the F keys need the Fn key."), FALSE, FALSE, 0);
    return box;
}

static GtkWidget *build_about_page(void)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *title = gtk_label_new(NULL);
    GtkWidget *orig = gtk_label_new("Made by aliysnm with love");
    GtkWidget *linux_credit = gtk_label_new("Linux version made by gokayly");
    GtkWidget *ai = gtk_label_new("Artificial intelligence was used, partially or fully, in writing this application.");
    const char *appdir = getenv("APPDIR");
    char icon_path[PATH_LEN];
    gtk_container_set_border_width(GTK_CONTAINER(box), 24);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    if (appdir && *appdir)
        snprintf(icon_path, sizeof(icon_path), "%s/androidport.png", appdir);
    else
        snprintf(icon_path, sizeof(icon_path), "%s/../settings/android.png", run_dir);
    if (access(icon_path, R_OK) == 0) {
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(icon_path, 72, 72, TRUE, NULL);
        if (pb) {
            gtk_box_pack_start(GTK_BOX(box), gtk_image_new_from_pixbuf(pb), FALSE, FALSE, 6);
            g_object_unref(pb);
        }
    }
    gtk_label_set_markup(GTK_LABEL(title), "<span size='xx-large' weight='bold'>AndroidPort</span>");
    gtk_label_set_line_wrap(GTK_LABEL(ai), TRUE);
    gtk_label_set_justify(GTK_LABEL(ai), GTK_JUSTIFY_CENTER);
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), orig, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(box), linux_credit, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(box), ai, FALSE, FALSE, 8);
    return box;
}

int main(int argc, char **argv)
{
    GtkWidget *vbox;
    init_paths();
    gtk_init(&argc, &argv);
    main_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(main_window), "AndroidPort Settings");
    gtk_window_set_default_size(GTK_WINDOW(main_window), 500, 470);
    gtk_window_set_resizable(GTK_WINDOW(main_window), FALSE);
    g_signal_connect(main_window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 8);
    notebook = gtk_notebook_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_modem_page(), gtk_label_new("Modem"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_calls_page(), gtk_label_new("Calls"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_adb_page(), gtk_label_new("ADB"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_shortcuts_page(), gtk_label_new("Shortcuts"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_about_page(), gtk_label_new("About"));
    g_signal_connect(notebook, "switch-page", G_CALLBACK(on_page_switch), NULL);

    status_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(status_label), 0.0f);
    gtk_box_pack_start(GTK_BOX(vbox), notebook, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), status_label, FALSE, FALSE, 2);
    gtk_container_add(GTK_CONTAINER(main_window), vbox);

    load_modem();
    g_timeout_add(1500, on_timer, NULL);
    gtk_widget_show_all(main_window);
    gtk_main();
    return 0;
}
