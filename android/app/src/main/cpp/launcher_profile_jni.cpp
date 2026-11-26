#include <jni.h>

#include "platform/settings_ini.h"

#include <vector>

namespace {

class JniUtf {
public:
    JniUtf(JNIEnv *env, jstring value)
        : env_(env), value_(value), chars_(value ? env->GetStringUTFChars(value, nullptr) : nullptr) {}
    ~JniUtf() { if (chars_) env_->ReleaseStringUTFChars(value_, chars_); }
    JniUtf(const JniUtf &) = delete;
    JniUtf &operator=(const JniUtf &) = delete;
    const char *get() const { return chars_; }

private:
    JNIEnv *env_;
    jstring value_;
    const char *chars_;
};

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_org_gt3enhanced_android_LauncherProfile_read(JNIEnv *env, jclass, jstring section, jstring key, jstring fallback)
{
    const JniUtf sec(env, section), name(env, key), def(env, fallback);
    if (!sec.get() || !name.get() || !def.get())
        return nullptr;
    char out[1024];
    settings_ini::GetPrivateProfileStringA(sec.get(), name.get(), def.get(), out, sizeof(out),
                                           settings_ini::ini_path().c_str());
    return env->NewStringUTF(out);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherProfile_write(JNIEnv *env, jclass, jstring section, jstring key, jstring value)
{
    const JniUtf sec(env, section), name(env, key), text(env, value);
    if (!sec.get() || !name.get() || (value && !text.get()))
        return JNI_FALSE;
    return settings_ini::WritePrivateProfileStringA(sec.get(), name.get(), text.get(),
                                                     settings_ini::ini_path().c_str());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_gt3enhanced_android_LauncherProfile_writeBatch(JNIEnv *env, jclass, jstring section, jobjectArray keys,
                                                       jobjectArray values)
{
    const JniUtf sec(env, section);
    if (!sec.get() || !keys || !values)
        return JNI_FALSE;
    const jsize count = env->GetArrayLength(keys);
    if (env->GetArrayLength(values) != count)
        return JNI_FALSE;
    std::vector<settings_ini::ProfileEdit> edits;
    edits.reserve(count);
    for (jsize i = 0; i < count; ++i) {
        const auto key = static_cast<jstring>(env->GetObjectArrayElement(keys, i));
        const auto value = static_cast<jstring>(env->GetObjectArrayElement(values, i));
        {
            const JniUtf name(env, key), text(env, value);
            if (!name.get() || (value && !text.get()))
                return JNI_FALSE;
            edits.push_back({name.get(), text.get() ? std::optional<std::string>(text.get()) : std::nullopt});
        }
        env->DeleteLocalRef(value);
        env->DeleteLocalRef(key);
    }
    return settings_ini::write_profile_keys(sec.get(), edits.data(), edits.size(), settings_ini::ini_path().c_str());
}
