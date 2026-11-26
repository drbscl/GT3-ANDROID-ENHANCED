#include <jni.h>
#include <android/asset_manager_jni.h>
#include <android/native_window_jni.h>

#include "device_input.h"
#include "game_overlays.h"
#include "host_disc_android.h"
#include "memcard_android.h"
#include "pad.h"
#include "pgl_android.h"
#include "soundtrack_android.h"
#include "platform/audio.h"
#include "platform/disc_image.h"
#include "platform/log.h"
#include "platform/scheduler.h"
#include "platform/memcard.h"
#include "platform/settings.h"
#include "platform/settings_ini.h"
#include "platform/ui_text.h"
#include "pc_static_init.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <string>
#include <time.h>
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
std::atomic<bool> started{false};
double displayClockHz;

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
    android_host::configure(files.c_str(), disc_image::scope().c_str());
    android_soundtrack::configure(files, disc_image::scope());
    android_input::load_profiles();
    sched::init();
    audio::init();
    started.store(true, std::memory_order_release);
    sched::start_main_thread(game_entry, nullptr, 1, 16 * 1024 * 1024);
    return nullptr;
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_GameActivity_preferredRefreshRate(JNIEnv *, jclass)
{
    return settings::display().refresh;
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

extern "C" JNIEXPORT void JNICALL
Java_org_gt3enhanced_android_GameActivity_setDisplayClock(JNIEnv *, jclass, jfloat refreshHz,
                                                          jlong frameTimeNanos)
{
    pgl_android::set_refresh_rate(refreshHz);
    if (!started.load(std::memory_order_acquire))
        return;

    // Match upstream: 59.90–60.10 Hz, or 2–4 display vblanks per game tick.
    const int multiple = std::isfinite(refreshHz) && refreshHz >= 59 && refreshHz <= 241
        ? static_cast<int>(std::lround(refreshHz / 60.0f)) : 0;
    const double rate = multiple ? static_cast<double>(refreshHz) / multiple : 0.0;
    timespec now{};
    const bool synced = settings::game_clock_variable() && rate >= 59.90 && rate <= 60.10 &&
                        frameTimeNanos > 0 && clock_gettime(CLOCK_MONOTONIC, &now) == 0;
    if (synced) {
        const int64_t elapsed = static_cast<int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec - frameTimeNanos;
        sched::set_display_clock(true, 1.0 / rate, sched::now_seconds() - elapsed * 1e-9);
    } else if (displayClockHz > 0.0) {
        sched::set_display_clock(false, 0.0, 0.0);
    }
    const double effective = synced ? rate : 0.0;
    if (effective != displayClockHz) {
        displayClockHz = effective;
        pclog::write("frame: Android game clock %s at %.3f Hz", synced ? "display-synced" : "static NTSC",
                     synced ? effective : 60000.0 / 1001.0);
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_GameActivity_addPlayTime(JNIEnv *, jclass, jlong seconds)
{
    if (seconds <= 0)
        return JNI_TRUE;
    const auto &ini = settings_ini::ini_path();
    char value[32];
    settings_ini::GetPrivateProfileStringA("Stats", "PlayTime", "0", value, sizeof(value), ini.c_str());
    auto total = std::strtoull(value, nullptr, 10);
    const auto increment = static_cast<unsigned long long>(seconds);
    if (total <= std::numeric_limits<unsigned long long>::max() - increment)
        total += increment;
    std::snprintf(value, sizeof(value), "%llu", total);
    return settings_ini::WritePrivateProfileStringA("Stats", "PlayTime", value, ini.c_str());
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
