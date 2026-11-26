#include <jni.h>

#include "host_mod_profile.h"
#include "launcher/disc_release.h"
#include "launcher/iso9660.h"
#include "launcher/volume.h"

#include <set>

namespace {

jobjectArray strings(JNIEnv *env, size_t count)
{
    const jclass type = env->FindClass("java/lang/String");
    return type ? env->NewObjectArray(static_cast<jsize>(count), type, nullptr) : nullptr;
}

jobjectArray io_error(JNIEnv *env, const std::wstring &message)
{
    const jclass type = env->FindClass("java/io/IOException");
    if (type)
        env->ThrowNew(type, std::string(message.begin(), message.end()).c_str());
    return nullptr;
}

} // namespace

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_ModManager_profile(JNIEnv *env, jclass)
{
    const auto mods = android_host::read_mods();
    const jobjectArray out = strings(env, mods.size());
    if (!out)
        return nullptr;
    for (size_t i = 0; i < mods.size(); ++i) {
        char value[34];
        value[0] = mods[i].enabled ? '+' : '-';
        std::memcpy(value + 1, mods[i].id.c_str(), sizeof(value) - 1);
        const jstring item = env->NewStringUTF(value);
        if (!item)
            return nullptr;
        env->SetObjectArrayElement(out, static_cast<jsize>(i), item);
        env->DeleteLocalRef(item);
    }
    return out;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_ModManager_templateDirectories(JNIEnv *env, jclass, jint fd)
{
    // This reader is local: the launcher may be checking another disc on its
    // own thread, and exporting a template must never replace that mount.
    iso9660::Image image;
    std::wstring error;
    if (!image.open_fd(fd, &error))
        return io_error(env, error);
    iso9660::Entry vol;
    if (!image.find("GT3.VOL", &vol, &error))
        return io_error(env, error);
    if (vol.is_directory || !image.inside_image(vol))
        return io_error(env, L"GT3.VOL is not a complete disc volume");

    std::vector<volume::File> files;
    const volume::Reader read = [&](uint64_t offset, void *buf, uint32_t size) {
        return image.read(vol, offset, buf, size, nullptr);
    };
    if (!volume::list_files(read, vol.size, &files, &error))
        return io_error(env, error);
    iso9660::Entry cnf;
    std::string config;
    if (image.find("SYSTEM.CNF", &cnf, &error) && !cnf.is_directory && cnf.size <= 4096)
        image.read_all(cnf, &config, &error);
    const auto version = disc_release::version_of(disc_release::boot_file(config));
    const auto region = volume::course_region(disc_release::default_language(version));
    const bool flat = volume::flat_courses(files);

    std::set<std::string> dirs;
    for (const auto &file : files) {
        const auto path = volume::unified_path(file.path, flat, region);
        auto sep = path.find_last_of('/');
        while (sep != path.npos && dirs.emplace(path.substr(0, sep)).second)
            sep = path.find_last_of('/', sep - 1);
    }
    const jobjectArray out = strings(env, dirs.size());
    if (!out)
        return nullptr;
    jsize i = 0;
    std::vector<jchar> name;
    for (const auto &dir : dirs) {
        // Disc identifiers are byte strings, not Java's modified UTF-8.
        name.assign(dir.begin(), dir.end());
        for (auto &c : name)
            c &= 0xff;
        const jstring item = env->NewString(name.data(), static_cast<jsize>(name.size()));
        if (!item)
            return nullptr;
        env->SetObjectArrayElement(out, i++, item);
        env->DeleteLocalRef(item);
    }
    return out;
}
