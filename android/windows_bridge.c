#define COBJMACROS
#define INITGUID
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <locationapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include "windows_bridge.h"

#define BATTERY_UNKNOWN 1
#define BATTERY_CHARGING 2
#define BATTERY_DISCHARGING 3
#define BATTERY_NOT_CHARGING 4
#define BATTERY_FULL 5

static ILocation *location;

void compat_power_status(CompatPower *power)
{
    SYSTEM_POWER_STATUS status;
    const char *fake = getenv("ANDROIDPORT_FAKE_BATTERY");
    if (fake) {
        power->plugged = 0;
        power->status = BATTERY_DISCHARGING;
        power->present = 1;
        power->level = atoi(fake);
        return;
    }
    power->plugged = 1;
    power->status = BATTERY_UNKNOWN;
    power->present = 0;
    power->level = 100;
    if (!GetSystemPowerStatus(&status) || (status.BatteryFlag & 128) || status.BatteryLifePercent > 100)
        return;
    power->present = 1;
    power->plugged = status.ACLineStatus == 1;
    power->level = status.BatteryLifePercent < 1 ? 1 : status.BatteryLifePercent;
    if (!power->plugged)
        power->status = BATTERY_DISCHARGING;
    else if (status.BatteryFlag != 255 && (status.BatteryFlag & 8))
        power->status = BATTERY_CHARGING;
    else
        power->status = power->level >= 100 ? BATTERY_FULL : BATTERY_NOT_CHARGING;
}

int compat_location_open(void)
{
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (getenv("ANDROIDPORT_FAKE_LOCATION"))
        return 1;
    if (!location && FAILED(CoCreateInstance(&CLSID_Location, NULL, CLSCTX_INPROC_SERVER, &IID_ILocation, (void **) &location))) {
        location = NULL;
        return 0;
    }
    ILocation_SetReportInterval(location, &IID_ILatLongReport, 1000);
    return 1;
}

int compat_location_read(CompatFix *fix)
{
    ILocationReport *report = NULL;
    ILatLongReport *position = NULL;
    LOCATION_REPORT_STATUS status = REPORT_NOT_SUPPORTED;
    int found = 0;
    if (getenv("ANDROIDPORT_FAKE_LOCATION")) {
        fix->latitude = 41.0082;
        fix->longitude = 28.9784;
        fix->altitude = 40;
        fix->accuracy = 50;
        return 1;
    }
    if (!location || FAILED(ILocation_GetReportStatus(location, &IID_ILatLongReport, &status)) || status != REPORT_RUNNING)
        return 0;
    if (FAILED(ILocation_GetReport(location, &IID_ILatLongReport, &report)) || !report)
        return 0;
    if (SUCCEEDED(ILocationReport_QueryInterface(report, &IID_ILatLongReport, (void **) &position))) {
        DOUBLE latitude = 0, longitude = 0, altitude = 0, radius = 0;
        if (SUCCEEDED(ILatLongReport_GetLatitude(position, &latitude)) && SUCCEEDED(ILatLongReport_GetLongitude(position, &longitude))) {
            if (FAILED(ILatLongReport_GetAltitude(position, &altitude)))
                altitude = 0;
            if (FAILED(ILatLongReport_GetErrorRadius(position, &radius)))
                radius = 1000;
            fix->latitude = latitude;
            fix->longitude = longitude;
            fix->altitude = altitude;
            fix->accuracy = (float) radius;
            found = 1;
        }
        ILatLongReport_Release(position);
    }
    ILocationReport_Release(report);
    return found;
}

void compat_location_close(void)
{
    if (location) {
        ILocation_Release(location);
        location = NULL;
    }
}

#define ERASE_PATH 2048

static void erase_contents(const wchar_t *folder)
{
    wchar_t pattern[ERASE_PATH], child[ERASE_PATH];
    WIN32_FIND_DATAW info;
    HANDLE search;
    _snwprintf(pattern, ERASE_PATH, L"%ls\\*", folder);
    pattern[ERASE_PATH - 1] = 0;
    search = FindFirstFileW(pattern, &info);
    if (search == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!wcscmp(info.cFileName, L".") || !wcscmp(info.cFileName, L".."))
            continue;
        _snwprintf(child, ERASE_PATH, L"%ls\\%ls", folder, info.cFileName);
        child[ERASE_PATH - 1] = 0;
        if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                erase_contents(child);
            SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
            RemoveDirectoryW(child);
        } else {
            SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(child);
        }
    } while (FindNextFileW(search, &info));
    FindClose(search);
}

void compat_erase_storage(void)
{
    wchar_t image[ERASE_PATH], full[ERASE_PATH], folder[ERASE_PATH];
    DWORD length = GetEnvironmentVariableW(L"COMPAT_ROOT", image, ERASE_PATH);
    if (!length || length >= ERASE_PATH || !GetFullPathNameW(image, ERASE_PATH, full, NULL))
        return;
    _snwprintf(folder, ERASE_PATH, L"\\\\?\\%ls\\storage\\sdcard", full);
    folder[ERASE_PATH - 1] = 0;
    erase_contents(folder);
}
