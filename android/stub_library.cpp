#include <jni.h>
#include <JNIHelp.h>
#include <stddef.h>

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

extern "C" jint JNI_OnLoad(JavaVM* vm, void*)
{
    JNIEnv* env = NULL;
    if (vm->GetEnv((void**) &env, JNI_VERSION_1_4) != JNI_OK)
        return -1;
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        if (jniRegisterNativeMethods(env, classes[i].itemName, classes[i].methods, classes[i].itemCount) < 0)
            return -1;
    }
    return JNI_VERSION_1_4;
}
