#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>

#include <utils/Errors.h>
#include <utils/Log.h>
#include <utils/Timers.h>
#include <utils/Vector.h>
#include <input/Keyboard.h>
#include <input/KeyCharacterMap.h>
#include <input/KeyLayoutMap.h>
#include <input/VirtualKeyMap.h>

#include "EventHub.h"
#include "input.h"

extern "C" const char* compat_translate_path(const char* file_path, char* buf, size_t span);
extern "C" const char* compat_runtime_dir(char* out, size_t size);

namespace android {

uint32_t getAbsAxisUsage(int32_t axis, uint32_t deviceClasses)
{
    if (deviceClasses & INPUT_DEVICE_CLASS_TOUCH) {
        switch (axis) {
        case ABS_X:
        case ABS_Y:
        case ABS_PRESSURE:
        case ABS_TOOL_WIDTH:
        case ABS_DISTANCE:
        case ABS_TILT_X:
        case ABS_TILT_Y:
            return INPUT_DEVICE_CLASS_TOUCH;
        }
    }
    return deviceClasses & INPUT_DEVICE_CLASS_JOYSTICK;
}

static const int QUEUE_SIZE = 1024;
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_cond = PTHREAD_COND_INITIALIZER;
static RawEvent queue[QUEUE_SIZE];
static int queue_head;
static int queue_tail;
static bool wake_flag;
static bool devices_reported;
static int screen_w = 1280;
static int screen_h = 800;
#define SCAN_APP_SELECT 580

static KeyMap key_map;
static sp<KeyCharacterMap> base_kcm;
static sp<KeyCharacterMap> overlay_kcm;
static sp<KeyCharacterMap> combined_kcm;
static sp<KeyCharacterMap> virtual_kcm;

static int read_record(int sock, InputRecord* record)
{
    unsigned char* p = (unsigned char*) record;
    size_t left = sizeof(*record);
    while (left > 0) {
        ssize_t n = recv(sock, p, left, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        p += (size_t) n;
        left -= (size_t) n;
    }
    return 1;
}

static void* reader_thread(void*)
{
    char rt[256];
    char path[108];
    compat_runtime_dir(rt, sizeof(rt));
    snprintf(path, sizeof(path), "%s/%s", rt, INPUT_SOCK_NAME);
    for (;;) {
        int sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (sock < 0) {
            usleep(200000);
            continue;
        }
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
        if (connect(sock, (struct sockaddr*) &addr, sizeof(addr)) != 0) {
            close(sock);
            usleep(200000);
            continue;
        }
        InputRecord record;
        while (read_record(sock, &record)) {
            pthread_mutex_lock(&queue_lock);
            int nextItem = (queue_tail + 1) % QUEUE_SIZE;
            if (nextItem != queue_head) {
                RawEvent& event = queue[queue_tail];
                event.when = systemTime(SYSTEM_TIME_MONOTONIC);
                event.deviceId = record.devId;
                event.type = record.kind;
                event.code = record.kod;
                event.value = record.val;
                queue_tail = nextItem;
            }
            if (record.kind == EV_SYN || record.kind == EV_KEY)
                pthread_cond_signal(&queue_cond);
            pthread_mutex_unlock(&queue_lock);
        }
        close(sock);
    }
    return NULL;
}

static int env_int(const char* itemName, int fallback)
{
    const char* val = getenv(itemName);
    int itemCount = val ? atoi(val) : 0;
    return itemCount > 0 ? itemCount : fallback;
}

static sp<KeyCharacterMap> load_kcm(const char* file_path, KeyCharacterMap::Format fmt)
{
    sp<KeyCharacterMap> keyMap;
    if (access(file_path, R_OK) == 0)
        KeyCharacterMap::load(String8(file_path), fmt, &keyMap);
    return keyMap;
}

EventHub::EventHub()
{
    screen_w = env_int("SCREEN_WIDTH", 1280);
    screen_h = env_int("SCREEN_HEIGHT", 800);

    key_map.keyLayoutFile = String8("/system/usr/keylayout/Generic.kl");
    KeyLayoutMap::load(key_map.keyLayoutFile, &key_map.keyLayoutMap);

    base_kcm = load_kcm("/system/usr/keychars/Generic.kcm", KeyCharacterMap::FORMAT_BASE);
    overlay_kcm = load_kcm("/data/system/window.kcm", KeyCharacterMap::FORMAT_OVERLAY);
    if (base_kcm != NULL && overlay_kcm != NULL)
        base_kcm = KeyCharacterMap::combine(base_kcm, overlay_kcm);
    combined_kcm = base_kcm;
    virtual_kcm = load_kcm("/system/usr/keychars/Virtual.kcm", KeyCharacterMap::FORMAT_BASE);

    pthread_t th;
    if (pthread_create(&th, NULL, reader_thread, NULL) == 0)
        pthread_detach(th);
}

EventHub::~EventHub()
{
}

uint32_t EventHub::getDeviceClasses(int32_t deviceId) const
{
    switch (deviceId) {
    case INPUT_TOUCH:
        return INPUT_DEVICE_CLASS_TOUCH;
    case INPUT_KEYBOARD:
        return INPUT_DEVICE_CLASS_KEYBOARD | INPUT_DEVICE_CLASS_DPAD;
    case VIRTUAL_KEYBOARD_ID:
        return INPUT_DEVICE_CLASS_KEYBOARD | INPUT_DEVICE_CLASS_ALPHAKEY | INPUT_DEVICE_CLASS_DPAD | INPUT_DEVICE_CLASS_VIRTUAL;
    }
    return 0;
}

InputDeviceIdentifier EventHub::getDeviceIdentifier(int32_t deviceId) const
{
    InputDeviceIdentifier ident;
    const char* itemName = deviceId == INPUT_TOUCH ? "Window touchscreen" : deviceId == INPUT_KEYBOARD ? "Window keyboard" : "Virtual";
    ident.name = String8(itemName);
    ident.uniqueId = String8(itemName);
    ident.descriptor = String8(itemName);
    return ident;
}

int32_t EventHub::getDeviceControllerNumber(int32_t) const
{
    return 0;
}

void EventHub::getConfiguration(int32_t deviceId, PropertyMap* outConfiguration) const
{
    if (deviceId == INPUT_TOUCH) {
        outConfiguration->addProperty(String8("touch.deviceType"), String8("touchScreen"));
        outConfiguration->addProperty(String8("touch.orientationAware"), String8("1"));
    } else if (deviceId == INPUT_KEYBOARD) {
        outConfiguration->addProperty(String8("keyboard.builtIn"), String8("1"));
    }
}

status_t EventHub::getAbsoluteAxisInfo(int32_t deviceId, int axis, RawAbsoluteAxisInfo* outAxisInfo) const
{
    outAxisInfo->clear();
    if (deviceId != INPUT_TOUCH || (axis != ABS_X && axis != ABS_Y))
        return -1;
    outAxisInfo->valid = true;
    outAxisInfo->maxValue = (axis == ABS_X ? screen_w : screen_h) - 1;
    return NO_ERROR;
}

bool EventHub::hasRelativeAxis(int32_t, int) const
{
    return false;
}

bool EventHub::hasInputProperty(int32_t deviceId, int property) const
{
    return deviceId == INPUT_TOUCH && property == INPUT_PROP_DIRECT;
}

status_t EventHub::mapKey(int32_t deviceId, int32_t scanCode, int32_t usageCode, int32_t* outKeycode, uint32_t* outFlags) const
{
    if (deviceId == INPUT_KEYBOARD) {
        if (scanCode == SCAN_APP_SELECT) {
            *outKeycode = AKEYCODE_APP_SWITCH;
            *outFlags = 0;
            return NO_ERROR;
        }
        if (combined_kcm != NULL && !combined_kcm->mapKey(scanCode, usageCode, outKeycode)) {
            *outFlags = 0;
            return NO_ERROR;
        }
        if (key_map.haveKeyLayout() && !key_map.keyLayoutMap->mapKey(scanCode, usageCode, outKeycode, outFlags))
            return NO_ERROR;
    }
    *outKeycode = 0;
    *outFlags = 0;
    return NAME_NOT_FOUND;
}

status_t EventHub::mapAxis(int32_t, int32_t, AxisInfo*) const
{
    return NAME_NOT_FOUND;
}

void EventHub::setExcludedDevices(const Vector<String8>&)
{
}

int32_t EventHub::getScanCodeState(int32_t, int32_t) const
{
    return AKEY_STATE_UP;
}

int32_t EventHub::getKeyCodeState(int32_t, int32_t) const
{
    return AKEY_STATE_UP;
}

int32_t EventHub::getSwitchState(int32_t, int32_t) const
{
    return AKEY_STATE_UNKNOWN;
}

status_t EventHub::getAbsoluteAxisValue(int32_t, int32_t, int32_t* outValue) const
{
    *outValue = 0;
    return -1;
}

bool EventHub::markSupportedKeyCodes(int32_t deviceId, size_t numCodes, const int32_t* keyCodes, uint8_t* outFlags) const
{
    if (deviceId != INPUT_KEYBOARD || !key_map.haveKeyLayout())
        return false;
    for (size_t i = 0; i < numCodes; i++) {
        Vector<int32_t> codeList;
        key_map.keyLayoutMap->findScanCodesForKey(keyCodes[i], &codeList);
        if (!codeList.isEmpty())
            outFlags[i] = 1;
    }
    return true;
}

size_t EventHub::getEvents(int timeoutMillis, RawEvent* buffer, size_t bufferSize)
{
    size_t itemCount = 0;
    pthread_mutex_lock(&queue_lock);
    if (!devices_reported && bufferSize >= 4) {
        static const int32_t ids[] = { VIRTUAL_KEYBOARD_ID, INPUT_KEYBOARD, INPUT_TOUCH };
        nsecs_t currentTime = systemTime(SYSTEM_TIME_MONOTONIC);
        for (int i = 0; i < 3; i++, itemCount++) {
            buffer[itemCount].when = currentTime;
            buffer[itemCount].deviceId = ids[i];
            buffer[itemCount].type = DEVICE_ADDED;
            buffer[itemCount].code = 0;
            buffer[itemCount].value = 0;
        }
        buffer[itemCount].when = currentTime;
        buffer[itemCount].deviceId = 0;
        buffer[itemCount].type = FINISHED_DEVICE_SCAN;
        buffer[itemCount].code = 0;
        buffer[itemCount].value = 0;
        itemCount++;
        devices_reported = true;
        pthread_mutex_unlock(&queue_lock);
        return itemCount;
    }
    if (queue_head == queue_tail && !wake_flag && timeoutMillis != 0) {
        if (timeoutMillis < 0) {
            pthread_cond_wait(&queue_cond, &queue_lock);
        } else {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += timeoutMillis / 1000;
            ts.tv_nsec += (long) (timeoutMillis % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&queue_cond, &queue_lock, &ts);
        }
    }
    wake_flag = false;
    while (queue_head != queue_tail && itemCount < bufferSize) {
        buffer[itemCount++] = queue[queue_head];
        queue_head = (queue_head + 1) % QUEUE_SIZE;
    }
    pthread_mutex_unlock(&queue_lock);
    return itemCount;
}

bool EventHub::hasScanCode(int32_t deviceId, int32_t scanCode) const
{
    return deviceId == INPUT_TOUCH && scanCode == BTN_TOUCH;
}

bool EventHub::hasLed(int32_t, int32_t) const
{
    return false;
}

void EventHub::setLedState(int32_t, int32_t, bool)
{
}

void EventHub::getVirtualKeyDefinitions(int32_t, Vector<VirtualKeyDefinition>& outVirtualKeys) const
{
    outVirtualKeys.clear();
}

sp<KeyCharacterMap> EventHub::getKeyCharacterMap(int32_t deviceId) const
{
    if (deviceId == INPUT_KEYBOARD)
        return combined_kcm;
    if (deviceId == VIRTUAL_KEYBOARD_ID)
        return virtual_kcm;
    return NULL;
}

bool EventHub::setKeyboardLayoutOverlay(int32_t deviceId, const sp<KeyCharacterMap>& map)
{
    if (deviceId != INPUT_KEYBOARD || base_kcm == NULL)
        return false;
    sp<KeyCharacterMap> newVal = map != NULL ? KeyCharacterMap::combine(base_kcm, map) : base_kcm;
    if (newVal == combined_kcm)
        return false;
    combined_kcm = newVal;
    return true;
}

void EventHub::vibrate(int32_t, nsecs_t)
{
}

void EventHub::cancelVibrate(int32_t)
{
}

void EventHub::requestReopenDevices()
{
}

void EventHub::wake()
{
    pthread_mutex_lock(&queue_lock);
    wake_flag = true;
    pthread_cond_signal(&queue_cond);
    pthread_mutex_unlock(&queue_lock);
}

void EventHub::dump(String8&)
{
}

void EventHub::monitor()
{
}

}
