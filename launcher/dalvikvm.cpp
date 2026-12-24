#include <jni.h>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
    std::vector<JavaVMOption> vmOptions;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        std::string textStr = argv[i];
        if ((textStr == "-cp" || textStr == "-classpath") && i + 1 < argc) {
            static std::string file_path;
            file_path = std::string("-Djava.class.path=") + argv[++i];
            JavaVMOption choice = { const_cast<char *>(file_path.c_str()), 0 };
            vmOptions.push_back(choice);
        } else {
            JavaVMOption choice = { argv[i], 0 };
            vmOptions.push_back(choice);
        }
    }
    if (i >= argc)
        return 2;

    JavaVMInitArgs vmArgs;
    vmArgs.version = JNI_VERSION_1_4;
    vmArgs.nOptions = static_cast<jint>(vmOptions.size());
    vmArgs.options = vmOptions.empty() ? 0 : &vmOptions[0];
    vmArgs.ignoreUnrecognized = JNI_FALSE;

    JavaVM *jvm = 0;
    JNIEnv *environment = 0;
    if (JNI_CreateJavaVM(&jvm, &environment, &vmArgs) < 0)
        return 1;

    std::string itemName = argv[i++];
    for (size_t k = 0; k < itemName.size(); k++) {
        if (itemName[k] == '.')
            itemName[k] = '/';
    }

    int retVal = 1;
    jclass stringClass = environment->FindClass("java/lang/String");
    jobjectArray vals = stringClass ? environment->NewObjectArray(argc - i, stringClass, 0) : 0;
    if (vals) {
        for (int k = 0; k < argc - i; k++) {
            jstring val = environment->NewStringUTF(argv[i + k]);
            environment->SetObjectArrayElement(vals, k, val);
            environment->DeleteLocalRef(val);
        }
        jclass clsRef = environment->FindClass(itemName.c_str());
        jmethodID input = clsRef ? environment->GetStaticMethodID(clsRef, "main", "([Ljava/lang/String;)V") : 0;
        if (input) {
            environment->CallStaticVoidMethod(clsRef, input, vals);
            retVal = environment->ExceptionCheck() ? 1 : 0;
        }
    }
    if (environment->ExceptionCheck())
        environment->ExceptionDescribe();

    jvm->DetachCurrentThread();
    jvm->DestroyJavaVM();
    return retVal;
}
