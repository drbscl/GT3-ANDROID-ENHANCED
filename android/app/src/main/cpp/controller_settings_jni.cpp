#include <jni.h>

#include "controller_profiles.h"
#include "device_input.h"
#include "wheel_calibration.h"
#include "platform/ui_text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {

using namespace input_map;

enum Field { kDeadzone, kInput, kSteeringFilter, kSteeringCurve };

class UtfChars {
public:
    UtfChars(JNIEnv *env, jstring text) : env(env), text(text), chars(text ? env->GetStringUTFChars(text, nullptr) : nullptr) {}
    ~UtfChars() { if (chars) env->ReleaseStringUTFChars(text, chars); }
    JNIEnv *env;
    jstring text;
    const char *chars;
};

bool valid_profile(int profile)
{
    return profile >= kController1 && profile < kProfileCount && profile != kDebugCamera;
}

bool valid_slot(int profile, int row, int slot)
{
    return valid_profile(profile) && row >= 0 && row < control_count(profile) &&
           slot >= 0 && slot < (is_hshifter(profile) ? 1 : kSlots);
}

void load_profile(const char *ini, int profile, Profile &p)
{
    load(ini, profile, &p);
    android_input::apply_android_defaults(ini, profile, p);
}

bool write(const char *ini, int profile, const char *key, const char *value)
{
    return settings_ini::WritePrivateProfileStringA(profile_section(profile), key, value, ini);
}

const char *field_key(int profile, int field, int index)
{
    if (!valid_profile(profile))
        return nullptr;
    if (field == kDeadzone)
        return index >= 0 && index < deadzone_count(profile) ? deadzone_key(profile, index) : nullptr;
    if (!is_wheel(profile))
        return nullptr;
    switch (field) {
    case kInput: return "Input";
    case kSteeringFilter: return "SteeringFilter";
    case kSteeringCurve: return "SteeringCurve";
    default: return nullptr;
    }
}

} // namespace

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_ControllerSettings_names(JNIEnv *env, jclass, jint profile, jboolean deadzones)
{
    const jclass stringClass = env->FindClass("java/lang/String");
    if (!stringClass)
        return nullptr;
    const int count = !valid_profile(profile) ? 0 : deadzones ? deadzone_count(profile) : control_count(profile);
    const jobjectArray result = env->NewObjectArray(count, stringClass, nullptr);
    if (!result)
        return nullptr;
    for (int row = 0; row < count; ++row) {
        const char *name = deadzones ? deadzone_name(profile, row) : control(profile, control_in_order(profile, row)).name;
        const jstring label = env->NewStringUTF(tr(name));
        if (!label)
            return nullptr;
        env->SetObjectArrayElement(result, row, label);
        env->DeleteLocalRef(label);
    }
    return result;
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_gt3enhanced_android_ControllerSettings_readBinding(JNIEnv *env, jclass, jstring path,
                                                            jint profile, jint row, jint slot)
{
    if (!valid_slot(profile, row, slot))
        return env->NewStringUTF("");
    const UtfChars ini(env, path);
    if (!ini.chars)
        return nullptr;
    Profile p;
    load_profile(ini.chars, profile, p);
    char text[300];
    format(p.map[control_in_order(profile, row)][slot], text, sizeof(text));
    return env->NewStringUTF(text);
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_ControllerSettings_readBindings(JNIEnv *env, jclass, jstring path, jint profile)
{
    const jclass stringClass = env->FindClass("java/lang/String");
    if (!stringClass)
        return nullptr;
    if (!valid_profile(profile))
        return env->NewObjectArray(0, stringClass, nullptr);
    const UtfChars ini(env, path);
    if (!ini.chars)
        return nullptr;
    Profile p;
    load_profile(ini.chars, profile, p);
    const int rows = control_count(profile), slots = is_hshifter(profile) ? 1 : kSlots;
    const jobjectArray result = env->NewObjectArray(rows * slots, stringClass, nullptr);
    if (!result)
        return nullptr;
    for (int row = 0; row < rows; ++row) {
        const int control = control_in_order(profile, row);
        for (int slot = 0; slot < slots; ++slot) {
            char text[300];
            format(p.map[control][slot], text, sizeof(text));
            const jstring label = env->NewStringUTF(text);
            if (!label)
                return nullptr;
            env->SetObjectArrayElement(result, row * slots + slot, label);
            env->DeleteLocalRef(label);
        }
    }
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_ControllerSettings_automaticShifterRows(JNIEnv *env, jclass, jstring path, jint profile)
{
    if (!is_hshifter(profile))
        return 0;
    const UtfChars ini(env, path);
    if (!ini.chars)
        return 0;
    Profile p;
    const unsigned mask = android_input::apply_android_defaults(ini.chars, profile, p);
    unsigned rows = 0;
    for (int row = 0; row < kHShifterControlCount; ++row)
        if (mask & (1u << control_in_order(profile, row)))
            rows |= 1u << row;
    return rows;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_ControllerSettings_writeBinding(JNIEnv *env, jclass, jstring path,
                                                             jint profile, jint row, jint slot, jstring binding)
{
    if (!valid_slot(profile, row, slot))
        return JNI_FALSE;
    const UtfChars ini(env, path), text(env, binding);
    if (!ini.chars || !text.chars || strpbrk(text.chars, "\r\n"))
        return JNI_FALSE;
    Binding parsed;
    if (!parse(text.chars, &parsed) || !slot_takes(profile, slot, parsed.source))
        return JNI_FALSE;
    if ((is_hshifter(profile) && slot_takes(0, parsed.source) && parsed.source != Source::none && !parsed.device) ||
        parsed.device > kMaxDevices ||
        (parsed.source == Source::joy_axis && parsed.index >= android_input::kAxes) ||
        (parsed.source == Source::joy_hat && parsed.index != 0) ||
        parsed.source == Source::mouse_motion || parsed.source == Source::mouse_wheel ||
        (parsed.source == Source::key && parsed.index <= 6))
        return JNI_FALSE;
    Profile p;
    load_profile(ini.chars, profile, p);
    const int c = control_in_order(profile, row);
    p.map[c][slot] = parsed;
    char a[300], b[300], line[600];
    format(p.map[c][0], a, sizeof(a));
    format(p.map[c][1], b, sizeof(b));
    std::snprintf(line, sizeof(line), "%s;%s", a, b);
    return write(ini.chars, profile, control(profile, c).key, line);
}

extern "C" JNIEXPORT jint JNICALL
Java_org_gt3enhanced_android_ControllerSettings_readValue(JNIEnv *env, jclass, jstring path,
                                                          jint profile, jint field, jint index)
{
    if (!field_key(profile, field, index))
        return 0;
    const UtfChars ini(env, path);
    if (!ini.chars)
        return 0;
    Profile p;
    load(ini.chars, profile, &p);
    switch (field) {
    case kDeadzone: return p.deadzone[index];
    case kInput: return p.controller;
    case kSteeringFilter: return p.steerFilter;
    case kSteeringCurve: return p.steerCurve;
    default: return 0;
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_ControllerSettings_writeValue(JNIEnv *env, jclass, jstring path,
                                                           jint profile, jint field, jint index, jint value)
{
    const char *key = field_key(profile, field, index);
    if (!key)
        return JNI_FALSE;
    const UtfChars ini(env, path);
    if (!ini.chars)
        return JNI_FALSE;
    if (field == kInput)
        return write(ini.chars, profile, key, value ? "controller" : "wheel");
    if (field == kSteeringFilter)
        return write(ini.chars, profile, key, value ? "on" : "off");
    char text[16];
    const int v = field == kDeadzone ? std::clamp<int>(value, 0, kDeadzoneMax)
                                   : std::clamp<int>(value, -kSteerCurveMax, kSteerCurveMax);
    std::snprintf(text, sizeof(text), "%d", v);
    return write(ini.chars, profile, key, text);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_gt3enhanced_android_ControllerSettings_readWheelDevice(JNIEnv *env, jclass, jstring path, jint profile,
                                                                 jboolean resolveSteering)
{
    if (!is_wheel(profile))
        return env->NewStringUTF("");
    const UtfChars ini(env, path);
    if (!ini.chars)
        return nullptr;
    Profile p;
    load(ini.chars, profile, &p);
    return env->NewStringUTF(p.device[0] || !resolveSteering ? p.device : steer_device(p));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_ControllerSettings_writeWheelDevice(JNIEnv *env, jclass, jstring path,
                                                                jint profile, jstring name)
{
    if (!is_wheel(profile))
        return JNI_FALSE;
    const UtfChars ini(env, path), device(env, name);
    if (!ini.chars || !device.chars || std::strlen(device.chars) >= sizeof(Profile::device) || strpbrk(device.chars, "\r\n"))
        return JNI_FALSE;
    return write(ini.chars, profile, "Device", *device.chars ? device.chars : "auto");
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_gt3enhanced_android_ControllerSettings_readWheelCalibrationId(JNIEnv *env, jclass, jstring path, jint profile)
{
    if (!is_wheel(profile))
        return env->NewStringUTF("");
    const UtfChars ini(env, path);
    if (!ini.chars)
        return nullptr;
    const auto cal = android_input::load_wheel_calibration(ini.chars, profile);
    return env->NewStringUTF(cal.descriptor);
}

extern "C" JNIEXPORT jintArray JNICALL
Java_org_gt3enhanced_android_ControllerSettings_readWheelCalibration(JNIEnv *env, jclass, jstring path, jint profile,
                                                                      jstring descriptor)
{
    if (!is_wheel(profile))
        return nullptr;
    const UtfChars ini(env, path), device(env, descriptor);
    if (!ini.chars || !device.chars)
        return nullptr;
    const auto cal = android_input::load_wheel_calibration(ini.chars, profile);
    if (!cal.descriptor[0] || std::strcmp(cal.descriptor, device.chars) != 0)
        return nullptr;
    const jintArray result = env->NewIntArray(cal.values.size());
    if (result)
        env->SetIntArrayRegion(result, 0, cal.values.size(), cal.values.data());
    return result;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_ControllerSettings_writeWheelCalibration(JNIEnv *env, jclass, jstring path, jint profile,
                                                                       jstring descriptor, jintArray values)
{
    if (!is_wheel(profile))
        return JNI_FALSE;
    const UtfChars ini(env, path), device(env, descriptor);
    if (!ini.chars)
        return JNI_FALSE;
    if (!descriptor && !values)
        return android_input::write_wheel_calibration(ini.chars, profile, nullptr);
    android_input::WheelCalibration cal;
    if (!device.chars || !values || env->GetArrayLength(values) != android_input::kCalibrationValues ||
        std::strlen(device.chars) >= sizeof(cal.descriptor))
        return JNI_FALSE;
    std::strcpy(cal.descriptor, device.chars);
    env->GetIntArrayRegion(values, 0, cal.values.size(), cal.values.data());
    return !env->ExceptionCheck() && android_input::write_wheel_calibration(ini.chars, profile, &cal);
}
