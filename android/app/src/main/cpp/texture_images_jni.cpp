#include <jni.h>
#include <android/bitmap.h>

#include <cstring>

#include "texture_pack_image.h"

namespace {
JavaVM *vm;
jclass images;
jmethodID decode, recycle;

struct DecoderThread {
    JNIEnv *env = nullptr;
    bool attached = false;

    DecoderThread()
    {
        attached = vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_EDETACHED &&
                   vm->AttachCurrentThread(&env, nullptr) == JNI_OK;
    }
    ~DecoderThread() { if (attached) vm->DetachCurrentThread(); }
};

bool bitmap(const std::string &path, android_textures::Image &out)
{
    thread_local DecoderThread thread;
    JNIEnv *env = thread.env;
    if (!env)
        return false;
    const auto name = env->NewByteArray(path.size());
    jobject picture = nullptr;
    if (name) {
        env->SetByteArrayRegion(name, 0, path.size(), reinterpret_cast<const jbyte *>(path.data()));
        if (!env->ExceptionCheck())
            picture = env->CallStaticObjectMethod(images, decode, name);
        env->DeleteLocalRef(name);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    if (!picture)
        return false;
    AndroidBitmapInfo info{};
    void *pixels = nullptr;
    bool ok = AndroidBitmap_getInfo(env, picture, &info) == ANDROID_BITMAP_RESULT_SUCCESS &&
        info.format == ANDROID_BITMAP_FORMAT_RGBA_8888 && info.stride >= info.width * 4 &&
        out.allocate(info.width, info.height, android_textures::mip_count(info.width, info.height),
                     android_textures::ImageFormat::rgba) &&
        AndroidBitmap_lockPixels(env, picture, &pixels) == ANDROID_BITMAP_RESULT_SUCCESS;
    if (ok) {
        const auto *src = static_cast<const uint8_t *>(pixels);
        const size_t pitch = info.width * 4;
        if (info.stride == pitch)
            std::memcpy(out.pixels.get(), src, pitch * info.height);
        else
            for (uint32_t y = 0; y < info.height; ++y)
                std::memcpy(out.pixels.get() + y * pitch, src + y * info.stride, pitch);
        AndroidBitmap_unlockPixels(env, picture);
    }
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->CallVoidMethod(picture, recycle);
    env->DeleteLocalRef(picture);
    if (env->ExceptionCheck())
        env->ExceptionClear();
    if (ok)
        android_textures::generate_mips(out);
    return ok;
}
} // namespace

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *machine, void *)
{
    JNIEnv *env;
    if (machine->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK)
        return JNI_ERR;
    const auto klass = env->FindClass("org/gt3enhanced/android/TextureImages");
    if (!klass)
        return JNI_ERR;
    decode = env->GetStaticMethodID(klass, "decode", "([B)Landroid/graphics/Bitmap;");
    if (!decode)
        return JNI_ERR;
    const auto bitmapClass = env->FindClass("android/graphics/Bitmap");
    if (!bitmapClass)
        return JNI_ERR;
    recycle = env->GetMethodID(bitmapClass, "recycle", "()V");
    env->DeleteLocalRef(bitmapClass);
    if (!recycle)
        return JNI_ERR;
    images = static_cast<jclass>(env->NewGlobalRef(klass));
    env->DeleteLocalRef(klass);
    if (!images)
        return JNI_ERR;
    vm = machine;
    android_textures::set_bitmap_decoder(bitmap);
    return JNI_VERSION_1_6;
}
