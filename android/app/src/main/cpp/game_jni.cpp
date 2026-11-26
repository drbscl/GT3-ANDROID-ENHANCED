#include <jni.h>
#include <android/asset_manager_jni.h>
#include <android/native_window_jni.h>

#include "device_input.h"
#include "game_overlays.h"
#include "memcard_android.h"
#include "pad.h"
#include "pgl_android.h"
#include "platform/audio.h"
#include "platform/disc_image.h"
#include "platform/log.h"
#include "platform/scheduler.h"
#include "platform/memcard.h"
#include "platform/settings.h"
#include "platform/ui_text.h"
#include "pc_static_init.h"

#include <mutex>
#include <string>
#include <unistd.h>

int gt3_main(int argc, char **argv);

namespace {

void game_entry(void *)
{
    pc_run_static_inits();
    char boot[] = "cdrom0:\\CORE.GT3;1";
    char *argv[]{boot, nullptr};
    const int result = gt3_main(1, argv);
    pclog::write("game: main returned %d", result);
    audio::shutdown();
    _exit(result);
}

std::mutex bootMutex;
bool started;

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_gt3enhanced_android_GameActivity_startGame(JNIEnv *env, jclass, jint fd, jstring filesDir,
                                                    jobject assets, jstring localeTag)
{
    const std::lock_guard<std::mutex> lock(bootMutex);
    if (started)
        return nullptr;
    const char *dir = env->GetStringUTFChars(filesDir, nullptr);
    if (!dir)
        return nullptr; // JNI has raised OutOfMemoryError.
    const std::string files(dir);
    env->ReleaseStringUTFChars(filesDir, dir);
    pclog::open((files + "/game.log").c_str());
    std::string error;
    if (!disc_image::mount_fd(fd, "Android game disc", "", "", &error)) {
        pclog::write("game: %s", error.c_str());
        return env->NewStringUTF(error.c_str());
    }
    if (!memcard::configure_android_storage(files.c_str()))
        return env->NewStringUTF("Could not initialize the game's save directory.");
    const char *locale = env->GetStringUTFChars(localeTag, nullptr);
    if (!locale)
        return nullptr;
    ui_text::initialize_android(AAssetManager_fromJava(env, assets), locale);
    env->ReleaseStringUTFChars(localeTag, locale);
    settings::load_android(files.c_str());
    sched::init();
    audio::init();
    started = true;
    sched::start_main_thread(game_entry, nullptr, 1, 16 * 1024 * 1024);
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameActivity_setGameSurface(JNIEnv *env, jclass, jobject surface, jfloat refreshHz)
{
    ANativeWindow *window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    pgl_android::set_refresh_rate(refreshHz);
    pgl_android::set_window(window);
    if (window)
        ANativeWindow_release(window);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_GameActivity_stopWhenSaveIdle(JNIEnv *, jclass)
{
    return !memcard::busy();
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameActivity_setPad(JNIEnv *, jclass, jint buttons, jint sticks,
                                                 jint leftTrigger, jint rightTrigger, jboolean active)
{
    if (!active) {
        android_pad::submit(0, nullptr, true);
        return;
    }
    gamepad::State state{};
    state.buttons = static_cast<uint16_t>(buttons);
    const uint32_t packed = static_cast<uint32_t>(sticks);
    for (unsigned i = 0; i < 4; ++i)
        state.sticks[i] = static_cast<uint8_t>(packed >> (8 * i));
    state.pressure[10] = static_cast<uint8_t>(leftTrigger);
    state.pressure[11] = static_cast<uint8_t>(rightTrigger);
    android_pad::submit(0, &state, false);
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_GameActivity_overlayText(JNIEnv *env, jclass)
{
    const auto text = android_overlays::snapshot();
    const auto klass = env->FindClass("java/lang/String");
    if (!klass)
        return nullptr;
    auto result = env->NewObjectArray(text.size(), klass, nullptr);
    if (!result)
        return nullptr;
    for (unsigned i = 0; i < text.size(); ++i) {
        if (text[i].empty())
            continue;
        const auto utf16 = android_overlays::utf16(text[i]);
        const auto value = env->NewString(reinterpret_cast<const jchar *>(utf16.data()), utf16.size());
        if (!value)
            return nullptr;
        env->SetObjectArrayElement(result, i, value);
        env->DeleteLocalRef(value);
    }
    return result;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_GameActivity_debugKey(JNIEnv *, jclass, jint key, jboolean down)
{
    return android_overlays::debug_key(key, down == JNI_TRUE);
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_GameWheelInput_profile(JNIEnv *, jclass, jint vendor, jint product,
                                                    jboolean wheelAxis, jboolean xAxis)
{
    return android_input::wheel_profile(vendor, product, wheelAxis == JNI_TRUE, xAxis == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameWheelInput_submit(JNIEnv *, jclass, jboolean connected,
                                                   jint steer, jint gas, jint brake, jint buttons,
                                                   jint hat, jint clutch, jint gate, jboolean gateHeld)
{
    android_input::submit_wheel(0, connected == JNI_TRUE, steer, gas, brake, buttons,
                                hat, clutch, gate, gateHeld == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameWheelInput_controllerClutch(JNIEnv *, jclass, jint value)
{
    android_input::submit_controller_clutch(0, value);
}

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameWheelInput_keyboardGate(JNIEnv *, jclass, jint gear, jboolean down)
{
    android_input::submit_keyboard_gate(0, gear, down == JNI_TRUE);
}
