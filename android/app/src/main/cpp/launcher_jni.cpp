#include <jni.h>
#include <android/asset_manager_jni.h>
#include <cstdio>

#include "platform/disc_image.h"
#include "platform/language.h"
#include "platform/settings.h"
#include "platform/settings_ini.h"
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
Java_org_gt3enhanced_android_LauncherActivity_reloadSettings(JNIEnv *, jclass)
{
    settings::load();
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_LauncherActivity_gameLanguage(JNIEnv *, jclass)
{
    return settings::language();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherActivity_skipIntroEnabled(JNIEnv *, jclass)
{
    return settings::skip_intro();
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

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_LauncherSettings_renderScale(JNIEnv *, jclass)
{
    return settings::render_scale();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setRenderScale(JNIEnv *, jclass, jint percent)
{
    settings::set_render_scale(percent);
}

extern "C" JNIEXPORT jdouble JNICALL
Java_org_gt3enhanced_android_LauncherSettings_frameCapMs(JNIEnv *, jclass)
{
    return settings::frame_cap_ms();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setFrameCapMs(JNIEnv *, jclass, jdouble ms)
{
    settings::set_frame_cap_ms(ms);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherSettings_vsync(JNIEnv *, jclass)
{
    return settings::vsync() > 0;
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setVsync(JNIEnv *, jclass, jboolean enabled)
{
    settings::set_vsync(enabled == JNI_TRUE ? 1 : 0);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherSettings_gameClockVariable(JNIEnv *, jclass)
{
    return settings::game_clock_variable();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setGameClockVariable(JNIEnv *, jclass, jboolean variable)
{
    settings::set_game_clock_variable(variable == JNI_TRUE);
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_LauncherSettings_menuAspect(JNIEnv *, jclass)
{
    return static_cast<jint>(settings::menu_aspect());
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setMenuAspect(JNIEnv *, jclass, jint aspect)
{
    settings::set_menu_aspect(static_cast<settings::MenuAspect>(aspect));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherSettings_movieStretch(JNIEnv *, jclass)
{
    return settings::movie_stretch();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setMovieStretch(JNIEnv *, jclass, jboolean stretch)
{
    settings::set_movie_stretch(stretch == JNI_TRUE);
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_LauncherSettings_refreshRate(JNIEnv *, jclass)
{
    return settings_ini::GetPrivateProfileIntA("Display", "Refresh", 0, settings_ini::ini_path().c_str());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setRefreshRate(JNIEnv *, jclass, jint hz)
{
    char value[16];
    std::snprintf(value, sizeof(value), "%d", hz);
    return settings_ini::WritePrivateProfileStringA("Display", "Refresh", value, settings_ini::ini_path().c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_LauncherSettings_raceCars(JNIEnv *, jclass)
{
    return settings::race_cars();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setRaceCars(JNIEnv *, jclass, jint cars)
{
    settings::set_race_cars(cars);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherSettings_raceCarsOverride(JNIEnv *, jclass)
{
    return settings::race_cars_override();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_LauncherSettings_setRaceCarsOverride(JNIEnv *, jclass, jboolean enabled)
{
    settings::set_race_cars_override(enabled == JNI_TRUE);
}
