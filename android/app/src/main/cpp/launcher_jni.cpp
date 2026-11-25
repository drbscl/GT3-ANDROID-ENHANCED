#include <jni.h>

#include "platform/disc_image.h"

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_LauncherActivity_indexDisc(JNIEnv *env, jclass, jint fd)
{
    std::string error;
    if (!disc_image::mount_fd(fd, "Android document", "", "", &error)) {
        const jclass io = env->FindClass("java/io/IOException");
        if (io != nullptr)
            env->ThrowNew(io, error.c_str());
        return 0;
    }
    return static_cast<jint>(disc_image::files().size());
}
