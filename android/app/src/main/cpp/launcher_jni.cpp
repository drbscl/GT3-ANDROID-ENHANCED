#include <jni.h>
#include <android/asset_manager_jni.h>

#include "platform/disc_image.h"
#include "platform/language.h"
#include "platform/settings.h"
#include "platform/ui_text.h"

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherActivity_loadSettings(JNIEnv *env, jclass, jstring filesDir,
                                                         jobject assets, jstring localeTag)
{
    const char *dir = env->GetStringUTFChars(filesDir, nullptr);
    if (dir) {
        const char *locale = env->GetStringUTFChars(localeTag, nullptr);
        if (locale) {
            ui_text::initialize_android(AAssetManager_fromJava(env, assets), locale);
            env->ReleaseStringUTFChars(localeTag, locale);
        }
        settings::load_android(dir);
        env->ReleaseStringUTFChars(filesDir, dir);
    }
}

extern "C" JNIEXPORT jintArray JNICALL
Java_org_gt3enhanced_android_LauncherActivity_indexDisc(JNIEnv *env, jclass, jint fd)
{
    std::string error;
    if (!disc_image::mount_fd(fd, "Android document", "", "", &error)) {
        const jclass io = env->FindClass("java/io/IOException");
        if (io != nullptr)
            env->ThrowNew(io, error.c_str());
        return nullptr;
    }
    jint installed = 0;
    for (int i = 0; i < language::kCount; ++i)
        if (language::installed(i))
            installed |= 1 << i;
    const jint result[]{static_cast<jint>(disc_image::files().size()), installed, language::disc_language(),
                        language::chosen()};
    jintArray info = env->NewIntArray(sizeof(result) / sizeof(*result));
    if (info)
        env->SetIntArrayRegion(info, 0, sizeof(result) / sizeof(*result), result);
    return info;
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherActivity_setGameLanguage(JNIEnv *, jclass, jint language)
{
    settings::set_language(language);
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherActivity_setSkipIntro(JNIEnv *, jclass, jboolean skip)
{
    settings::set_skip_intro(skip == JNI_TRUE);
}
