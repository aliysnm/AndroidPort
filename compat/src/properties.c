#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cutils/properties.h>

FILE *compat_fopen(const char *path, const char *mode);

#define PERSIST_FILE "/data/persist.prop"

typedef struct PropEntry {
    char itemName[PROPERTY_KEY_MAX];
    char val[PROPERTY_VALUE_MAX];
    struct PropEntry *nextItem;
} PropEntry;

static PropEntry *props;
static SRWLOCK lockObj = SRWLOCK_INIT;
static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
static volatile LONG net_read_done;

static PropEntry *find_obj(const char *itemName)
{
    PropEntry *o;
    for (o = props; o; o = o->nextItem) {
        if (strcmp(o->itemName, itemName) == 0)
            return o;
    }
    return NULL;
}

static int writeOut(const char *itemName, const char *val)
{
    PropEntry *o;
    if (strlen(itemName) >= PROPERTY_KEY_MAX || strlen(val) >= PROPERTY_VALUE_MAX)
        return -1;
    o = find_obj(itemName);
    if (!o) {
        o = (PropEntry *) calloc(1, sizeof(*o));
        if (!o)
            return -1;
        strcpy(o->itemName, itemName);
        o->nextItem = props;
        props = o;
    }
    strcpy(o->val, val);
    return 0;
}

static void read_from_file(const char *file_path)
{
    char line[512];
    FILE *file_ops = compat_fopen(file_path, "r");
    if (!file_ops)
        return;
    while (fgets(line, sizeof(line), file_ops)) {
        char *eqSign;
        line[strcspn(line, "\r\n")] = 0;
        eqSign = strchr(line, '=');
        if (line[0] == '#' || !eqSign || eqSign == line)
            continue;
        *eqSign = 0;
        writeOut(line, eqSign + 1);
    }
    fclose(file_ops);
}

static void write_persist(const char *itemName, const char *val)
{
    FILE *file_ops = compat_fopen(PERSIST_FILE, "a");
    if (!file_ops)
        return;
    fprintf(file_ops, "%s=%s\n", itemName, val);
    fclose(file_ops);
}

static BOOL CALLBACK loadMethod(PINIT_ONCE first, PVOID paramPtr, PVOID *ctx)
{
    (void) first;
    (void) paramPtr;
    (void) ctx;
    read_from_file("/default.prop");
    read_from_file("/system/build.prop");
    read_from_file("/data/local.prop");
    read_from_file("/data/hardware.prop");
    read_from_file(PERSIST_FILE);
    return TRUE;
}

int property_get(const char *key, char *value, const char *default_value)
{
    PropEntry *o;
    InitOnceExecuteOnce(&init_once, loadMethod, NULL, NULL);
    AcquireSRWLockShared(&lockObj);
    o = find_obj(key);
    if (o && o->val[0]) {
        strcpy(value, o->val);
        if (strcmp(key, "config.disable_network") == 0 && InterlockedIncrement(&net_read_done) > 1)
            strcpy(value, "0");
    } else {
        value[0] = 0;
        if (default_value)
            snprintf(value, PROPERTY_VALUE_MAX, "%s", default_value);
    }
    ReleaseSRWLockShared(&lockObj);
    return (int) strlen(value);
}

int __system_property_get(const char *name, char *value)
{
    return property_get(name, value, NULL);
}

static void power_request(const char *kind)
{
    char name[64];
    HANDLE event;
    snprintf(name, sizeof(name), "Local\\AndroidPort.%s", kind);
    event = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
    if (event) {
        SetEvent(event);
        CloseHandle(event);
    }
}

static void power_property(const char *key, const char *value)
{
    if (!strcmp(key, "ctl.start") && !strcmp(value, "pre-recovery"))
        power_request("recovery");
    else if (strcmp(key, "sys.powerctl"))
        return;
    else if (!strncmp(value, "shutdown", 8))
        power_request("shutdown");
    else if (!strncmp(value, "reboot", 6))
        power_request(strstr(value, "recovery") ? "recovery" : "reboot");
}

int property_set(const char *key, const char *value)
{
    int retVal;
    InitOnceExecuteOnce(&init_once, loadMethod, NULL, NULL);
    AcquireSRWLockExclusive(&lockObj);
    retVal = writeOut(key, value ? value : "");
    ReleaseSRWLockExclusive(&lockObj);
    if (retVal == 0 && strncmp(key, "persist.", 8) == 0)
        write_persist(key, value ? value : "");
    if (retVal == 0 && value)
        power_property(key, value);
    return retVal;
}

int property_list(void (*propfn)(const char *key, const char *value, void *cookie), void *cookie)
{
    PropEntry *o;
    InitOnceExecuteOnce(&init_once, loadMethod, NULL, NULL);
    AcquireSRWLockShared(&lockObj);
    for (o = props; o; o = o->nextItem)
        propfn(o->itemName, o->val, cookie);
    ReleaseSRWLockShared(&lockObj);
    return 0;
}
