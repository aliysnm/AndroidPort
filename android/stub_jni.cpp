#include <jni.h>
#include <JNIHelp.h>
#include <string.h>
#include <unistd.h>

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

#include "empty_table.h"

extern "C" int compat_audio_register(JNIEnv* env);
extern "C" int register_webcam_camera(JNIEnv* env);

static jobject wait_event()
{
    for (;;)
        sleep(1000);
}

static jboolean return_true() { return JNI_TRUE; }

namespace android {

int register_compat_empty(JNIEnv* env)
{
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        for (int j = 0; j < classes[i].itemCount; j++) {
            JNINativeMethod* y = &classes[i].methods[j];
            if (!strcmp(y->name, "nativeWaitForNextEvent"))
                y->fnPtr = (void*) wait_event;
            if (!strcmp(y->name, "checkSELinuxAccess") || !strcmp(y->name, "native_restorecon") || !strcmp(y->name, "setFSCreateContext") || !strcmp(y->name, "setFileContext"))
                y->fnPtr = (void*) return_true;
        }
        if (jniRegisterNativeMethods(env, classes[i].itemName, classes[i].methods, classes[i].itemCount) < 0)
            return -1;
    }
    if (register_webcam_camera(env) < 0)
        return -1;
    return compat_audio_register(env) < 0 ? -1 : 0;
}

}
