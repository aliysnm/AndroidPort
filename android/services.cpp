#include <jni.h>
#include <JNIHelp.h>
#include <pthread.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <utils/Errors.h>
#include <utils/Mutex.h>
#include <utils/Timers.h>
#include <binder/IInterface.h>
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <cutils/properties.h>
#include <gui/ISensorEventConnection.h>
#include <gui/ISensorServer.h>
#include <gui/Sensor.h>
#include <utils/SystemClock.h>
#include <utils/Vector.h>

#include "windows_bridge.h"

namespace android {
int register_android_server_InputApplicationHandle(JNIEnv* env);
int register_android_server_InputWindowHandle(JNIEnv* env);
int register_android_server_InputManager(JNIEnv* env);
int register_android_server_PowerManagerService(JNIEnv* env);
}

using namespace android;

typedef struct ClassDef {
    const char* itemName;
    JNINativeMethod* methods;
    int itemCount;
} ClassDef;

static void stub_void() {}
static jboolean stub_false() { return JNI_FALSE; }
static jint stub_int() { return 0; }
static jlong stub_long() { return 0; }
static jfloat stub_float() { return 0; }
static jdouble stub_double() { return 0; }
static jobject stub_object() { return NULL; }

#include "table.h"

class SensorServer : public BnSensorServer {
    virtual Vector<Sensor> getSensorList() { return Vector<Sensor>(); }
    virtual sp<ISensorEventConnection> createSensorEventConnection() { return NULL; }
};

static pthread_mutex_t battery_mutex = PTHREAD_MUTEX_INITIALIZER;

class BatteryRegistry : public BBinder {
public:
    void watch()
    {
        CompatPower last;
        compat_power_status(&last);
        for (;;) {
            sleep(1);
            CompatPower power;
            compat_power_status(&power);
            if (!memcmp(&power, &last, sizeof(power)))
                continue;
            last = power;
            pthread_mutex_lock(&battery_mutex);
            Vector< sp<IBinder> > current(listeners);
            pthread_mutex_unlock(&battery_mutex);
            for (size_t i = 0; i < current.size(); i++)
                notify_listener(current[i], power);
        }
    }

private:
    Vector< sp<IBinder> > listeners;

    virtual const String16& getInterfaceDescriptor() const
    {
        static const String16 itemName("android.os.IBatteryPropertiesRegistrar");
        return itemName;
    }

    static void notify_listener(const sp<IBinder>& listener, const CompatPower& power)
    {
        Parcel payload, response;
        payload.writeInterfaceToken(String16("android.os.IBatteryPropertiesListener"));
        payload.writeInt32(1);
        payload.writeInt32(power.plugged);
        payload.writeInt32(0);
        payload.writeInt32(0);
        payload.writeInt32(power.status);
        payload.writeInt32(2);
        payload.writeInt32(power.present);
        payload.writeInt32(power.level);
        payload.writeInt32(4200);
        payload.writeInt32(0);
        payload.writeInt32(0);
        payload.writeInt32(250);
        payload.writeString16(String16("Li-ion"));
        listener->transact(IBinder::FIRST_CALL_TRANSACTION, payload, &response, IBinder::FLAG_ONEWAY);
    }

    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t flags)
    {
        if (code == IBinder::FIRST_CALL_TRANSACTION || code == IBinder::FIRST_CALL_TRANSACTION + 1) {
            if (!data.enforceInterface(getInterfaceDescriptor()))
                return PERMISSION_DENIED;
            sp<IBinder> listener = data.readStrongBinder();
            if (code == IBinder::FIRST_CALL_TRANSACTION && listener != NULL) {
                pthread_mutex_lock(&battery_mutex);
                listeners.add(listener);
                pthread_mutex_unlock(&battery_mutex);
                CompatPower power;
                compat_power_status(&power);
                notify_listener(listener, power);
            }
            reply->writeNoException();
            return NO_ERROR;
        }
        return BBinder::onTransact(code, data, reply, flags);
    }
};

struct BatteryWatch {
    JavaVM* jvm;
    BatteryRegistry* registry;
};

static void* watch_battery(void* payload)
{
    BatteryWatch* watch = (BatteryWatch*) payload;
    JNIEnv* env = NULL;
    if (watch->jvm->AttachCurrentThread(&env, NULL) == JNI_OK)
        watch->registry->watch();
    delete watch;
    return NULL;
}

class KeystoreService : public BBinder {
    enum { TEST = 1, GET = 2, DEL = 4, EXIST = 5, SAW = 6, SIGN = 14, GET_PUBKEY = 16, DEL_KEY = 17, GETMTIME = 20, CLEAR_UID = 23 };
    enum { NO_ERROR_CODE = 1, UNINITIALIZED = 3, SYSTEM_ERROR = 4, KEY_NOT_FOUND = 7 };

    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t flags)
    {
        if (code < IBinder::FIRST_CALL_TRANSACTION || code > IBinder::LAST_CALL_TRANSACTION || !reply)
            return BBinder::onTransact(code, data, reply, flags);
        reply->writeNoException();
        if (code == GET || code == SIGN || code == GET_PUBKEY)
            reply->writeInt32(-1);
        else if (code == SAW)
            reply->writeInt32(0);
        else if (code == GETMTIME)
            reply->writeInt64(-1);
        else if (code == TEST)
            reply->writeInt32(UNINITIALIZED);
        else if (code == EXIST)
            reply->writeInt32(KEY_NOT_FOUND);
        else if (code == DEL || code == DEL_KEY || code == CLEAR_UID)
            reply->writeInt32(NO_ERROR_CODE);
        else
            reply->writeInt32(SYSTEM_ERROR);
        return NO_ERROR;
    }
};

class NetworkService : public BBinder {
public:
    NetworkService() : mDescriptor("android.net.IConnectivityManager") {}

private:
    enum { TX_ACTIVE_NET = 4, TX_ACTIVE_NET_UID = 5, TX_NET_TYPE = 6, TX_ALL_NETS = 7, TX_PROV_OR_ACTIVE = 8, TX_SUPPORTED = 9,
           NET_TYPE_MOBILE = 0, NET_TYPE_WIFI = 1 };

    virtual const String16& getInterfaceDescriptor() const
    {
        return mDescriptor;
    }

    static void write_net_info(Parcel* reply)
    {
        reply->writeInt32(1);
        reply->writeInt32(NET_TYPE_WIFI);
        reply->writeInt32(0);
        reply->writeString16(String16("WIFI"));
        reply->writeString16(String16(""));
        reply->writeString16(String16("CONNECTED"));
        reply->writeString16(String16("CONNECTED"));
        reply->writeInt32(0);
        reply->writeInt32(1);
        reply->writeInt32(0);
        reply->writeInt32(0);
        reply->writeString16(NULL, 0);
        reply->writeString16(String16("AndroidPort"));
    }

    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t flags)
    {
        if (code < IBinder::FIRST_CALL_TRANSACTION || code > IBinder::LAST_CALL_TRANSACTION || !reply)
            return BBinder::onTransact(code, data, reply, flags);
        if (!data.enforceInterface(mDescriptor))
            return PERMISSION_DENIED;
        reply->writeNoException();
        if (code == TX_ACTIVE_NET || code == TX_ACTIVE_NET_UID || code == TX_PROV_OR_ACTIVE) {
            write_net_info(reply);
        } else if (code == TX_NET_TYPE) {
            if (data.readInt32() == NET_TYPE_WIFI)
                write_net_info(reply);
            else
                reply->writeInt32(0);
        } else if (code == TX_SUPPORTED) {
            reply->writeInt32(data.readInt32() == NET_TYPE_MOBILE ? 1 : 0);
        } else if (code == TX_ALL_NETS) {
            reply->writeInt32(1);
            write_net_info(reply);
        } else {
            reply->writeInt32(0);
        }
        return NO_ERROR;
    }

    const String16 mDescriptor;
};

class StorageService : public BBinder {
public:
    StorageService() : mDescriptor("IMountService"), mMounted(true) {}

private:
    enum { REGISTER_LISTENER = 1, UNREGISTER_LISTENER = 2, USB_CONNECTED = 3, MOUNT_VOLUME = 6, UNMOUNT_VOLUME = 7,
           FORMAT_VOLUME = 8, STORAGE_USERS = 9, VOLUME_STATE = 10, SHUTDOWN = 20, IS_EMULATED = 26, VOLUME_LIST = 30,
           ENCRYPTION_STATE = 32 };

    virtual const String16& getInterfaceDescriptor() const
    {
        return mDescriptor;
    }

    const char* state()
    {
        Mutex::Autolock lock(mLock);
        return mMounted ? "mounted" : "unmounted";
    }

    void set_mounted(bool mounted)
    {
        Vector<sp<IBinder> > listeners;
        {
            Mutex::Autolock lock(mLock);
            if (mMounted == mounted)
                return;
            mMounted = mounted;
            listeners = mListeners;
        }
        for (size_t i = 0; i < listeners.size(); i++) {
            Parcel request;
            request.writeInterfaceToken(String16("IMountServiceListener"));
            request.writeString16(String16("/storage/sdcard"));
            request.writeString16(String16(mounted ? "unmounted" : "mounted"));
            request.writeString16(String16(mounted ? "mounted" : "unmounted"));
            listeners[i]->transact(IBinder::FIRST_CALL_TRANSACTION + 1, request, NULL, IBinder::FLAG_ONEWAY);
        }
    }

    void set_listener(const sp<IBinder>& listener, bool wanted)
    {
        Mutex::Autolock lock(mLock);
        for (size_t i = 0; i < mListeners.size(); i++) {
            if (mListeners[i] == listener) {
                mListeners.removeAt(i);
                break;
            }
        }
        if (wanted && listener != NULL)
            mListeners.push(listener);
    }

    void write_volume(Parcel* reply)
    {
        reply->writeInt32(1);
        reply->writeInt32(1);
        reply->writeInt32(0x00010001);
        reply->writeString16(String16("/storage/sdcard"));
        reply->writeInt32(0x01040516);
        reply->writeInt32(1);
        reply->writeInt32(0);
        reply->writeInt32(1);
        reply->writeInt32(0);
        reply->writeInt32(0);
        reply->writeInt64(0);
        reply->writeString16(NULL, 0);
        reply->writeString16(NULL, 0);
        reply->writeString16(NULL, 0);
        reply->writeString16(String16(state()));
    }

    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t flags)
    {
        if (code < IBinder::FIRST_CALL_TRANSACTION || code > IBinder::LAST_CALL_TRANSACTION || !reply)
            return BBinder::onTransact(code, data, reply, flags);
        if (code == SHUTDOWN && data.enforceInterface(mDescriptor, NULL)) {
            sp<IBinder> observer = data.readStrongBinder();
            if (observer != NULL) {
                Parcel request;
                request.writeInterfaceToken(String16("IMountShutdownObserver"));
                request.writeInt32(0);
                observer->transact(IBinder::FIRST_CALL_TRANSACTION, request, NULL, IBinder::FLAG_ONEWAY);
            }
        }
        if ((code == REGISTER_LISTENER || code == UNREGISTER_LISTENER) && data.enforceInterface(mDescriptor, NULL))
            set_listener(data.readStrongBinder(), code == REGISTER_LISTENER);
        else if (code == MOUNT_VOLUME || code == UNMOUNT_VOLUME)
            set_mounted(code == MOUNT_VOLUME);
        else if (code == FORMAT_VOLUME)
            compat_erase_storage();
        reply->writeNoException();
        if (code == VOLUME_STATE)
            reply->writeString16(String16(state()));
        else if (code == VOLUME_LIST)
            write_volume(reply);
        else if (code == ENCRYPTION_STATE || code == IS_EMULATED)
            reply->writeInt32(1);
        else
            reply->writeInt32(0);
        return NO_ERROR;
    }

    const String16 mDescriptor;
    Mutex mLock;
    Vector<sp<IBinder> > mListeners;
    bool mMounted;
};

class StubService : public BBinder {
public:
    explicit StubService(const char* desc) : mDescriptor(desc) {}

private:
    virtual const String16& getInterfaceDescriptor() const
    {
        return mDescriptor;
    }

    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t flags)
    {
        if (code < IBinder::FIRST_CALL_TRANSACTION || code > IBinder::LAST_CALL_TRANSACTION)
            return BBinder::onTransact(code, data, reply, flags);
        if (reply) {
            reply->writeNoException();
            reply->writeInt32(0);
        }
        return NO_ERROR;
    }

    const String16 mDescriptor;
};

class CountryService : public BBinder {
public:
    CountryService() : mDescriptor("android.location.ICountryDetector") {}

private:
    enum { DETECT_COUNTRY = 1, LOCAL_SETTING = 3 };

    virtual const String16& getInterfaceDescriptor() const
    {
        return mDescriptor;
    }

    virtual status_t onTransact(uint32_t code, const Parcel& data, Parcel* reply, uint32_t flags)
    {
        if (code < IBinder::FIRST_CALL_TRANSACTION || code > IBinder::LAST_CALL_TRANSACTION || !reply)
            return BBinder::onTransact(code, data, reply, flags);
        reply->writeNoException();
        if (code == DETECT_COUNTRY) {
            char country[PROPERTY_VALUE_MAX];
            property_get("persist.sys.country", country, "");
            if (!country[0])
                property_get("ro.product.locale.region", country, "TR");
            reply->writeInt32(1);
            reply->writeString16(String16(country));
            reply->writeInt32(LOCAL_SETTING);
            reply->writeInt64(0);
        }
        return NO_ERROR;
    }

    const String16 mDescriptor;
};

static void load_resources(JNIEnv* env)
{
    jclass zygote = env->FindClass("com/android/internal/os/ZygoteInit");
    jmethodID loadMethod = zygote ? env->GetStaticMethodID(zygote, "preloadResources", "()V") : NULL;
    if (loadMethod)
        env->CallStaticVoidMethod(zygote, loadMethod);
    if (env->ExceptionCheck())
        env->ExceptionClear();
}

static void* keep_screen_on(void* payload)
{
    JavaVM* jvm = (JavaVM*) payload;
    JNIEnv* env = NULL;
    sp<IBinder> powerSvc;
    if (jvm->AttachCurrentThread(&env, NULL) != JNI_OK)
        return NULL;
    while ((powerSvc = defaultServiceManager()->checkService(String16("power"))) == NULL)
        sleep(2);
    sp<IBinder> lockObj = new BBinder();
    for (;;) {
        sleep(20);
        Parcel payload, response;
        payload.writeInterfaceToken(String16("android.os.IPowerManager"));
        payload.writeStrongBinder(lockObj);
        payload.writeInt32(0x0000000a);
        payload.writeString16(String16("window"));
        payload.writeString16(String16("android"));
        payload.writeInt32(0);
        if (powerSvc->transact(IBinder::FIRST_CALL_TRANSACTION, payload, &response) == NO_ERROR && response.readExceptionCode() == 0)
            break;
    }
    jvm->DetachCurrentThread();
    return NULL;
}

static void init_system_services(JNIEnv* env, jobject)
{
    pthread_t screen;
    JavaVM* jvm = NULL;
    if (env->GetJavaVM(&jvm) == JNI_OK && pthread_create(&screen, NULL, keep_screen_on, jvm) == 0)
        pthread_detach(screen);
    load_resources(env);
    defaultServiceManager()->addService(String16("sensorservice"), new SensorServer());
    BatteryRegistry* battery = new BatteryRegistry();
    defaultServiceManager()->addService(String16("batterypropreg"), battery);
    pthread_t watcher;
    if (jvm) {
        BatteryWatch* watch = new BatteryWatch();
        watch->jvm = jvm;
        watch->registry = battery;
        if (pthread_create(&watcher, NULL, watch_battery, watch) == 0)
            pthread_detach(watcher);
    }
    defaultServiceManager()->addService(String16("android.security.keystore"), new KeystoreService());
    defaultServiceManager()->addService(String16("mount"), new StorageService());
    defaultServiceManager()->addService(String16("network_management"), new StubService("android.os.INetworkManagementService"));
    defaultServiceManager()->addService(String16("country_detector"), new CountryService());
    defaultServiceManager()->addService(String16("connectivity"), new NetworkService());
    defaultServiceManager()->addService(String16("wifi"), new StubService("android.net.wifi.IWifiManager"));
}

#define ALARM_TYPE_COUNT 4

static pthread_mutex_t alarm_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t alarm_cond = PTHREAD_COND_INITIALIZER;
static int64_t alarm_time[ALARM_TYPE_COUNT] = { -1, -1, -1, -1 };

static int64_t now_ms(int kind)
{
    if (kind < 2) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        return (int64_t) tv.tv_sec * 1000 + tv.tv_usec / 1000;
    }
    return elapsedRealtime();
}

static jint alarm_ac(JNIEnv*, jobject)
{
    return 1;
}

static void alarm_set(JNIEnv*, jobject, jint, jint kind, jlong sec, jlong nano)
{
    if (kind < 0 || kind >= ALARM_TYPE_COUNT)
        return;
    pthread_mutex_lock(&alarm_mutex);
    alarm_time[kind] = sec * 1000 + nano / 1000000;
    pthread_cond_broadcast(&alarm_cond);
    pthread_mutex_unlock(&alarm_mutex);
}

static jint alarm_wait(JNIEnv*, jobject, jint)
{
    pthread_mutex_lock(&alarm_mutex);
    for (;;) {
        int mask = 0;
        int64_t nearest_ms = 1000;
        for (int kind = 0; kind < ALARM_TYPE_COUNT; kind++) {
            if (alarm_time[kind] < 0)
                continue;
            int64_t remaining = alarm_time[kind] - now_ms(kind);
            if (remaining <= 0) {
                mask |= 1 << kind;
                alarm_time[kind] = -1;
            } else if (remaining < nearest_ms) {
                nearest_ms = remaining;
            }
        }
        if (mask) {
            pthread_mutex_unlock(&alarm_mutex);
            return mask;
        }
        struct timeval tv;
        gettimeofday(&tv, NULL);
        int64_t dest = (int64_t) tv.tv_sec * 1000000 + tv.tv_usec + nearest_ms * 1000;
        struct timespec endPos;
        endPos.tv_sec = dest / 1000000;
        endPos.tv_nsec = (dest % 1000000) * 1000;
        pthread_cond_timedwait(&alarm_cond, &alarm_mutex, &endPos);
    }
}

static jint return_one() { return 1; }

static pthread_mutex_t gps_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gps_changed = PTHREAD_COND_INITIALIZER;
static bool gps_wanted;
static jobject gps_provider;
static JavaVM* gps_vm;

static bool gps_is_wanted()
{
    pthread_mutex_lock(&gps_mutex);
    bool wanted = gps_wanted;
    pthread_mutex_unlock(&gps_mutex);
    return wanted;
}

static void* gps_thread(void*)
{
    JNIEnv* env = NULL;
    if (gps_vm->AttachCurrentThread(&env, NULL) != JNI_OK)
        return NULL;
    jclass clsRef = env->GetObjectClass(gps_provider);
    jmethodID location = env->GetMethodID(clsRef, "reportLocation", "(IDDDFFFJ)V");
    jmethodID status = env->GetMethodID(clsRef, "reportStatus", "(I)V");
    if (!location || !status) {
        env->ExceptionClear();
        gps_vm->DetachCurrentThread();
        return NULL;
    }
    for (;;) {
        pthread_mutex_lock(&gps_mutex);
        while (!gps_wanted)
            pthread_cond_wait(&gps_changed, &gps_mutex);
        pthread_mutex_unlock(&gps_mutex);
        if (compat_location_open()) {
            env->CallVoidMethod(gps_provider, status, 1);
            while (gps_is_wanted()) {
                CompatFix fix;
                if (compat_location_read(&fix)) {
                    env->CallVoidMethod(gps_provider, location, 0x13, fix.latitude, fix.longitude, fix.altitude, 0.0f, 0.0f,
                                        fix.accuracy, (jlong) now_ms(0));
                    if (env->ExceptionCheck())
                        env->ExceptionClear();
                }
                sleep(1);
            }
            env->CallVoidMethod(gps_provider, status, 2);
            compat_location_close();
        } else {
            sleep(5);
        }
        if (env->ExceptionCheck())
            env->ExceptionClear();
    }
    return NULL;
}

static jboolean gps_true() { return JNI_TRUE; }

static jboolean gps_init(JNIEnv* env, jobject self)
{
    pthread_t worker;
    if (!gps_provider && env->GetJavaVM(&gps_vm) == JNI_OK) {
        gps_provider = env->NewGlobalRef(self);
        if (pthread_create(&worker, NULL, gps_thread, NULL) == 0)
            pthread_detach(worker);
    }
    return JNI_TRUE;
}

static void gps_set_wanted(bool wanted)
{
    pthread_mutex_lock(&gps_mutex);
    gps_wanted = wanted;
    pthread_cond_signal(&gps_changed);
    pthread_mutex_unlock(&gps_mutex);
}

static jboolean gps_start(JNIEnv*, jobject)
{
    gps_set_wanted(true);
    return JNI_TRUE;
}

static jboolean gps_stop(JNIEnv*, jobject)
{
    gps_set_wanted(false);
    return JNI_TRUE;
}

typedef struct CustomMethod {
    const char* clsRef;
    const char* itemName;
    void* fn;
} CustomMethod;

static const CustomMethod custom_methods[] = {
    { "com/android/server/SystemServer", "nativeInit", (void*) init_system_services },
    { "com/android/server/AlarmManagerService", "init", (void*) alarm_ac },
    { "com/android/server/AlarmManagerService", "set", (void*) alarm_set },
    { "com/android/server/AlarmManagerService", "waitForAlarm", (void*) alarm_wait },
    { "com/android/server/LightsService", "init_native", (void*) return_one },
    { "com/android/server/location/GpsLocationProvider", "native_is_supported", (void*) gps_true },
    { "com/android/server/location/GpsLocationProvider", "native_init", (void*) gps_init },
    { "com/android/server/location/GpsLocationProvider", "native_set_position_mode", (void*) gps_true },
    { "com/android/server/location/GpsLocationProvider", "native_start", (void*) gps_start },
    { "com/android/server/location/GpsLocationProvider", "native_stop", (void*) gps_stop },
};

extern "C" jint JNI_OnLoad(JavaVM* vm, void*)
{
    JNIEnv* env = NULL;
    if (vm->GetEnv((void**) &env, JNI_VERSION_1_4) != JNI_OK)
        return -1;
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        for (int j = 0; j < classes[i].itemCount; j++) {
            JNINativeMethod* y = &classes[i].methods[j];
            for (size_t k = 0; k < sizeof(custom_methods) / sizeof(custom_methods[0]); k++) {
                if (!strcmp(custom_methods[k].clsRef, classes[i].itemName) && !strcmp(custom_methods[k].itemName, y->name))
                    y->fnPtr = custom_methods[k].fn;
            }
        }
        if (jniRegisterNativeMethods(env, classes[i].itemName, classes[i].methods, classes[i].itemCount) < 0)
            return -1;
    }
    register_android_server_PowerManagerService(env);
    register_android_server_InputApplicationHandle(env);
    register_android_server_InputWindowHandle(env);
    register_android_server_InputManager(env);
    return JNI_VERSION_1_4;
}
