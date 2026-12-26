#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "windows_bridge.h"

static int read_text_file(const char *path, char *out, size_t size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    if (!fgets(out, (int) size, f)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
    return 1;
}

void compat_power_status(CompatPower *power)
{
    const char *fake = getenv("ANDROIDPORT_FAKE_BATTERY");
    DIR *dir;
    struct dirent *ent;
    int found_bat = 0;
    int ac_online = 0;
    power->plugged = 1;
    power->status = 5;
    power->present = 1;
    power->level = 100;
    if (fake && *fake) {
        int val = atoi(fake);
        if (val < 0)
            val = 0;
        if (val > 100)
            val = 100;
        power->plugged = 0;
        power->status = 3;
        power->present = 1;
        power->level = val;
        return;
    }
    dir = opendir("/sys/class/power_supply");
    if (!dir)
        return;
    while ((ent = readdir(dir)) != NULL) {
        char p[512];
        char type[64];
        char val[64];
        if (ent->d_name[0] == '.')
            continue;
        snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", ent->d_name);
        if (!read_text_file(p, type, sizeof(type)))
            continue;
        if (!strcmp(type, "Mains")) {
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", ent->d_name);
            if (read_text_file(p, val, sizeof(val)) && atoi(val) != 0)
                ac_online = 1;
        } else if (!strcmp(type, "Battery") && !found_bat) {
            found_bat = 1;
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/capacity", ent->d_name);
            if (read_text_file(p, val, sizeof(val))) {
                int lvl = atoi(val);
                if (lvl < 0)
                    lvl = 0;
                if (lvl > 100)
                    lvl = 100;
                power->level = lvl;
            }
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/status", ent->d_name);
            if (read_text_file(p, val, sizeof(val))) {
                if (!strcmp(val, "Charging")) {
                    power->plugged = 1;
                    power->status = 2;
                } else if (!strcmp(val, "Full")) {
                    power->plugged = 1;
                    power->status = 5;
                } else if (!strcmp(val, "Discharging")) {
                    power->plugged = 0;
                    power->status = 3;
                } else {
                    power->plugged = ac_online;
                    power->status = 4;
                }
            }
        }
    }
    closedir(dir);
    if (!found_bat) {
        power->plugged = 1;
        power->status = 5;
        power->present = 1;
        power->level = 100;
    }
}

static int fake_location = 0;

int compat_location_open(void)
{
    const char *fake = getenv("ANDROIDPORT_FAKE_LOCATION");
    fake_location = (fake && atoi(fake) != 0) ? 1 : 0;
    return fake_location;
}

int compat_location_read(CompatFix *fix)
{
    if (!fake_location || !fix)
        return 0;
    fix->latitude = 41.0082;
    fix->longitude = 28.9784;
    fix->altitude = 30.0;
    fix->accuracy = 15.0f;
    return 1;
}

void compat_location_close(void)
{
    fake_location = 0;
}

static void erase_tree(const char *path, int depth)
{
    DIR *dir = opendir(path);
    struct dirent *ent;
    if (!dir || depth > 32) {
        if (dir)
            closedir(dir);
        return;
    }
    while ((ent = readdir(dir)) != NULL) {
        char child[4096];
        struct stat st;
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
            erase_tree(child, depth + 1);
            rmdir(child);
        } else {
            unlink(child);
        }
    }
    closedir(dir);
}

void compat_erase_storage(void)
{
    const char *root = getenv("COMPAT_ROOT");
    char sdcard[4096];
    if (!root || !*root)
        return;
    snprintf(sdcard, sizeof(sdcard), "%s/storage/sdcard", root);
    erase_tree(sdcard, 0);
}
