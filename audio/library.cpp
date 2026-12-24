#include <jni.h>
#include <JNIHelp.h>
#include <stddef.h>

extern "C" int REGISTER_FN(JNIEnv* env);

extern "C" jint JNI_OnLoad(JavaVM* vm, void*)
{
    JNIEnv* env = NULL;
    if (vm->GetEnv((void**) &env, JNI_VERSION_1_4) != JNI_OK || REGISTER_FN(env) < 0)
        return -1;
    return JNI_VERSION_1_4;
}
