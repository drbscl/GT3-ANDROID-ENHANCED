#include <jni.h>

#include "device_input.h"

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_GameInput_addDevice(JNIEnv *env, jclass, jint id, jstring name, jstring descriptor,
                                                 jint kind, jboolean canSteer, jboolean g27,
                                                 jboolean alphabeticKeyboard, jint buttons)
{
    const char *text = env->GetStringUTFChars(name, nullptr);
    if (!text)
        return -1;
    const char *deviceKey = env->GetStringUTFChars(descriptor, nullptr);
    const int result = deviceKey ? android_input::add_device(id, text, deviceKey, kind, canSteer == JNI_TRUE,
                                                             g27 == JNI_TRUE, alphabeticKeyboard == JNI_TRUE, buttons)
                                 : -1;
    if (deviceKey)
        env->ReleaseStringUTFChars(descriptor, deviceKey);
    env->ReleaseStringUTFChars(name, text);
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_GameInput_removeDevice(JNIEnv *, jclass, jint id)
{
    return android_input::remove_device(id);
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameInput_resetDevices(JNIEnv *, jclass)
{
    android_input::reset_devices();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameInput_releasePrimary(JNIEnv *, jclass)
{
    android_input::release_primary();
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_GameInput_submitMotion(JNIEnv *env, jclass, jint id, jintArray axes,
                                                    jint axisMask, jint hat, jint wheelActivity, jboolean activity)
{
    jint values[android_input::kAxes];
    env->GetIntArrayRegion(axes, 0, android_input::kAxes, values);
    if (env->ExceptionCheck())
        return 0;
    return android_input::motion(id, values, axisMask, hat, wheelActivity, activity == JNI_TRUE);
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_GameInput_submitButton(JNIEnv *, jclass, jint id, jint pad, jint joy, jint hat,
                                                    jint trigger, jboolean down, jboolean activity)
{
    return android_input::button(id, pad, joy, hat, trigger, down == JNI_TRUE, activity == JNI_TRUE);
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_GameInput_submitKey(JNIEnv *, jclass, jint id, jint vk, jboolean down)
{
    return android_input::key(id, vk, down == JNI_TRUE);
}
