#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "compat.h"
#include <sys/system_properties.h>

typedef struct PropNode {
    char key[PROP_NAME_MAX + 1];
    char val[PROP_VALUE_MAX + 1];
    struct PropNode *next;
} PropNode;

static PropNode *prop_head = NULL;
static pthread_rwlock_t prop_lock = PTHREAD_RWLOCK_INITIALIZER;
static pthread_once_t prop_once = PTHREAD_ONCE_INIT;
static int net_read_done = 0;

int compat_power_signal(const char *kind)
{
    struct sockaddr_un addr;
    char rt[256];
    char msg[64];
    int sock;
    int ok = 0;
    compat_runtime_dir(rt, sizeof(rt));
    sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sock < 0)
        return 0;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/power.sock", rt);
    if (connect(sock, (struct sockaddr *) &addr, sizeof(addr)) == 0) {
        int n = snprintf(msg, sizeof(msg), "%s\n", kind);
        ok = send(sock, msg, (size_t) n, MSG_NOSIGNAL) == n;
    }
    close(sock);
    return ok;
}

static void put_prop_locked(const char *key, const char *val)
{
    PropNode *p;
    for (p = prop_head; p; p = p->next) {
        if (!strcmp(p->key, key)) {
            snprintf(p->val, sizeof(p->val), "%s", val);
            return;
        }
    }
    p = (PropNode *) calloc(1, sizeof(*p));
    if (!p)
        return;
    snprintf(p->key, sizeof(p->key), "%s", key);
    snprintf(p->val, sizeof(p->val), "%s", val);
    p->next = prop_head;
    prop_head = p;
}

static void load_file_locked(const char *virtual_path)
{
    char host[4096];
    char line[256];
    FILE *f = fopen(compat_translate_path(virtual_path, host, sizeof(host)), "rb");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        char *eq;
        if (line[0] == '#' || line[0] == '\r' || line[0] == '\n')
            continue;
        eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq++ = 0;
        eq[strcspn(eq, "\r\n")] = 0;
        if (line[0])
            put_prop_locked(line, eq);
    }
    fclose(f);
}

static void init_props(void)
{
    pthread_rwlock_wrlock(&prop_lock);
    load_file_locked("/default.prop");
    load_file_locked("/system/build.prop");
    load_file_locked("/data/local.prop");
    load_file_locked("/data/hardware.prop");
    load_file_locked("/data/persist.prop");
    pthread_rwlock_unlock(&prop_lock);
}

int property_get(const char *key, char *value, const char *default_value)
{
    PropNode *p;
    int found = 0;
    pthread_once(&prop_once, init_props);
    if (!key || !value)
        return 0;
    if (!strcmp(key, "config.disable_network")) {
        if (__atomic_add_fetch(&net_read_done, 1, __ATOMIC_RELAXED) > 1) {
            strcpy(value, "0");
            return 1;
        }
    }
    pthread_rwlock_rdlock(&prop_lock);
    for (p = prop_head; p; p = p->next) {
        if (!strcmp(p->key, key)) {
            snprintf(value, PROP_VALUE_MAX, "%s", p->val);
            found = 1;
            break;
        }
    }
    pthread_rwlock_unlock(&prop_lock);
    if (!found) {
        if (default_value)
            snprintf(value, PROP_VALUE_MAX, "%s", default_value);
        else
            value[0] = 0;
    }
    return (int) strlen(value);
}

int __system_property_get(const char *name, char *value)
{
    return property_get(name, value, "");
}

int property_set(const char *key, const char *value)
{
    pthread_once(&prop_once, init_props);
    if (!key || !value || strlen(key) >= PROP_NAME_MAX || strlen(value) >= PROP_VALUE_MAX)
        return -1;
    pthread_rwlock_wrlock(&prop_lock);
    put_prop_locked(key, value);
    pthread_rwlock_unlock(&prop_lock);
    if (!strncmp(key, "persist.", 8)) {
        char host[4096];
        FILE *f = fopen(compat_translate_path("/data/persist.prop", host, sizeof(host)), "ab");
        if (f) {
            fprintf(f, "%s=%s\n", key, value);
            fclose(f);
        }
    }
    if (!strcmp(key, "ctl.start") && !strcmp(value, "pre-recovery")) {
        compat_power_signal("recovery");
    } else if (!strcmp(key, "sys.powerctl")) {
        if (!strncmp(value, "shutdown", 8))
            compat_power_signal("shutdown");
        else if (!strncmp(value, "reboot,recovery", 15))
            compat_power_signal("recovery");
        else if (!strncmp(value, "reboot", 6))
            compat_power_signal("reboot");
    }
    return 0;
}

int property_list(void (*propfn)(const char *key, const char *value, void *cookie), void *cookie)
{
    PropNode *p;
    pthread_once(&prop_once, init_props);
    if (!propfn)
        return 0;
    pthread_rwlock_rdlock(&prop_lock);
    for (p = prop_head; p; p = p->next)
        propfn(p->key, p->val, cookie);
    pthread_rwlock_unlock(&prop_lock);
    return 0;
}
