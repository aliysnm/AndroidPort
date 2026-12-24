#include <jni.h>
#include <JNIHelp.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static jlong directory_size(const char* path, int depth)
{
    struct stat info;
    if (depth > 64 || stat(path, &info) != 0)
        return 0;
    if (!S_ISDIR(info.st_mode))
        return info.st_size;
    DIR* dir = opendir(path);
    if (!dir)
        return 0;
    jlong total = 0;
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        char child[1024];
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        total += directory_size(child, depth + 1);
    }
    closedir(dir);
    return total;
}

static jlong measure_directory(JNIEnv* env, jclass, jstring path)
{
    const char* chars = path ? env->GetStringUTFChars(path, NULL) : NULL;
    if (!chars)
        return 0;
    jlong total = directory_size(chars, 0);
    env->ReleaseStringUTFChars(path, chars);
    return total;
}

static JNINativeMethod methods[] = {
    { (char*) "native_measureDirectory", (char*) "(Ljava/lang/String;)J", (void*) measure_directory },
};

extern "C" jint JNI_OnLoad(JavaVM* vm, void*)
{
    JNIEnv* env = NULL;
    if (vm->GetEnv((void**) &env, JNI_VERSION_1_4) != JNI_OK)
        return -1;
    if (jniRegisterNativeMethods(env, "com/android/defcontainer/MeasurementUtils", methods, 1) < 0)
        return -1;
    return JNI_VERSION_1_4;
}
