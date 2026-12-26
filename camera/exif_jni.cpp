#include <stddef.h>
#include <jni.h>

namespace {

jboolean appendThumbnail(JNIEnv*, jobject, jstring, jstring) { return JNI_FALSE; }
void saveAttributes(JNIEnv*, jobject, jstring, jstring) {}
void commitChanges(JNIEnv*, jobject, jstring) {}
jstring getAttributes(JNIEnv* env, jobject, jstring) { return env->NewStringUTF("0 "); }
jbyteArray getThumbnail(JNIEnv*, jobject, jstring) { return NULL; }
jlongArray getThumbnailRange(JNIEnv*, jobject, jstring) { return NULL; }

const JNINativeMethod methods[] = {
    { (char*) "appendThumbnailNative", (char*) "(Ljava/lang/String;Ljava/lang/String;)Z", (void*) appendThumbnail },
    { (char*) "saveAttributesNative", (char*) "(Ljava/lang/String;Ljava/lang/String;)V", (void*) saveAttributes },
    { (char*) "commitChangesNative", (char*) "(Ljava/lang/String;)V", (void*) commitChanges },
    { (char*) "getAttributesNative", (char*) "(Ljava/lang/String;)Ljava/lang/String;", (void*) getAttributes },
    { (char*) "getThumbnailNative", (char*) "(Ljava/lang/String;)[B", (void*) getThumbnail },
    { (char*) "getThumbnailRangeNative", (char*) "(Ljava/lang/String;)[J", (void*) getThumbnailRange },
};

}

extern "C" jint JNI_OnLoad(JavaVM* vm, void*)
{
    JNIEnv* env = NULL;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_4) != JNI_OK)
        return -1;
    jclass type = env->FindClass("android/media/ExifInterface");
    if (!type || env->RegisterNatives(type, methods, sizeof(methods) / sizeof(methods[0])) < 0)
        return -1;
    return JNI_VERSION_1_4;
}
