#include <jni.h>

#include "engine/sound/native/bgm_files.h"
#include "platform/disc_image.h"
#include "soundtrack_android.h"
#include "soundtrack_mp3.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace spu2;
using namespace android_soundtrack;

using Fields = std::array<std::string, 6>; // file, title, artist, format, rate, frames

enum class Command { original, silence, tags, move, remove, add, assign };

jstring game_string(JNIEnv *env, std::string_view value)
{
    std::u16string utf16(value.begin(), value.end());
    for (auto &c : utf16)
        c &= 0xff; // Unsign the Latin-1 bytes used by the game and the MP3 parser.
    return env->NewString(reinterpret_cast<const jchar *>(utf16.data()), utf16.size());
}

std::string game_text(JNIEnv *env, jstring str)
{
    if (!str)
        return {};
    const jchar *data = env->GetStringChars(str, nullptr);
    if (!data)
        return {};
    std::string text;
    const jsize size = env->GetStringLength(str);
    text.reserve(size);
    for (jsize i = 0; i < size; ++i) {
        const jchar c = data[i];
        if (c >= 0xdc00 && c <= 0xdfff && i > 0 && data[i - 1] >= 0xd800 && data[i - 1] <= 0xdbff)
            continue;
        text.push_back(c > 255 ? '?' : c < 32 ? ' ' : static_cast<char>(c));
    }
    env->ReleaseStringChars(str, data);
    return text;
}

template <size_t N>
jobjectArray strings(JNIEnv *env, jclass string, const std::array<std::string, N> &fields)
{
    jobjectArray result = env->NewObjectArray(N, string, nullptr);
    if (!result)
        return nullptr;
    for (size_t i = 0; i < N; ++i) {
        jstring value = game_string(env, fields[i]);
        if (!value)
            return nullptr;
        env->SetObjectArrayElement(result, i, value);
        env->DeleteLocalRef(value);
    }
    return result;
}

template <size_t N>
std::array<std::string, N> string_fields(JNIEnv *env, jobjectArray fields)
{
    std::array<std::string, N> result;
    if (fields && env->GetArrayLength(fields) == N) {
        for (size_t i = 0; i < N; ++i) {
            auto v = static_cast<jstring>(env->GetObjectArrayElement(fields, i));
            result[i] = game_text(env, v);
            env->DeleteLocalRef(v);
        }
    }
    return result;
}

jbyteArray image_bytes(JNIEnv *env, const uint8_t *image, size_t size)
{
    if (size == 0 || size > kMaxPlaylistBytes)
        return nullptr;
    const auto bytes = env->NewByteArray(static_cast<jsize>(size));
    if (bytes)
        env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(size), reinterpret_cast<const jbyte *>(image));
    return bytes;
}

bool read_list(JNIEnv *env, jbyteArray image, AdsList *list, bool *ordered = nullptr)
{
    const auto length = image ? env->GetArrayLength(image) : 0;
    if (length <= 0 || static_cast<uint32_t>(length) > kMaxPlaylistBytes)
        return false;
    auto *bytes = env->GetByteArrayElements(image, nullptr);
    if (!bytes)
        return false;
    std::string error;
    const auto *data = reinterpret_cast<const uint8_t *>(bytes);
    const bool ok = ads_inf_read(data, length, list, &error);
    if (ordered)
        *ordered = ordered_playlist(data, length);
    env->ReleaseByteArrayElements(image, bytes, JNI_ABORT);
    return ok;
}

int disc_read(void *user, uint32_t offset, void *buffer, uint32_t length)
{
    const auto &file = *static_cast<const disc_image::File *>(user);
    if (offset >= file.size)
        return 0;
    length = std::min(length, file.size - offset);
    if (file.packed) {
        const auto raw = disc_image::unpacked(file);
        if (!raw)
            return -1;
        std::memcpy(buffer, raw->data() + offset, length);
    } else if (!disc_image::read(file, offset, buffer, length)) {
        return -1;
    }
    return length;
}

int fd_read(void *user, uint32_t offset, void *buffer, uint32_t length)
{
    return pread(*static_cast<const int *>(user), buffer, length, offset);
}

Fields track_fields(std::string file, const BgmFileInfo &info)
{
    return {std::move(file), info.title, info.artist, bgm_describe(info),
            std::to_string(info.rate), std::to_string(info.frames)};
}

uint32_t number(const std::string &text)
{
    uint32_t result = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() ? result : 0;
}

AdsListTrack make_track(Fields fields)
{
    AdsListTrack track;
    track.file = std::move(fields[0]);
    track.title = fields[1].empty() ? bgm_base_name(track.file) : std::move(fields[1]);
    track.artist = fields[2].empty() ? "unknown" : std::move(fields[2]);
    track.hasTitle = track.hasArtist = true;
    track.rate = number(fields[4]);
    track.length = number(fields[5]);
    return track;
}

unsigned char ascii_lower(unsigned char c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

bool same_file(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return ascii_lower(x) == ascii_lower(y);
    });
}

bool bgm_folder(std::string_view name)
{
    return name.size() > 4 && same_file(name.substr(0, 3), "bgm") && (name[3] == '/' || name[3] == '\\') &&
           name.find_first_of("/\\", 4) == std::string_view::npos;
}

} // namespace

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_SoundtrackManager_captureMountedDisc(JNIEnv *env, jclass)
{
    // Launcher disc indexing calls this while it still owns the mounted image.
    const auto *archive = disc_image::find("bgm\\ads.inf");
    if (!archive || archive->size > kMaxPlaylistBytes || disc_image::scope().empty())
        return nullptr;
    std::vector<uint8_t> bytes(archive->size);
    if (disc_read(const_cast<disc_image::File *>(archive), 0, bytes.data(), archive->size) != static_cast<int>(archive->size))
        return nullptr;

    std::vector<Fields> tracks;
    for (const auto &entry : disc_image::files()) {
        if (!bgm_folder(entry.rel))
            continue;
        auto name = entry.rel.substr(4);
        BgmFileInfo info;
        if (bgm_music_name(name) && bgm_probe(disc_read, const_cast<disc_image::File *>(&entry), entry.size,
                                             &info, false, true) && info.frames > 0)
            tracks.push_back(track_fields(std::move(name), info));
    }
    std::sort(tracks.begin(), tracks.end(), [](const Fields &a, const Fields &b) {
        return std::lexicographical_compare(a[0].begin(), a[0].end(), b[0].begin(), b[0].end(), [](char x, char y) {
            return ascii_lower(x) < ascii_lower(y);
        });
    });

    const jclass string = env->FindClass("java/lang/String");
    const jclass stringArray = env->FindClass("[Ljava/lang/String;");
    const jclass object = env->FindClass("java/lang/Object");
    if (!string || !stringArray || !object)
        return nullptr;
    auto result = env->NewObjectArray(3, object, nullptr);
    auto files = env->NewObjectArray(tracks.size(), stringArray, nullptr);
    if (!result || !files)
        return nullptr;
    for (size_t i = 0; i < tracks.size(); ++i) {
        auto row = strings(env, string, tracks[i]);
        if (!row)
            return nullptr;
        env->SetObjectArrayElement(files, i, row);
        env->DeleteLocalRef(row);
    }
    auto scope = env->NewStringUTF(disc_image::scope().c_str());
    auto image = image_bytes(env, bytes.data(), bytes.size());
    if (!scope || !image)
        return nullptr;
    env->SetObjectArrayElement(result, 0, scope);
    env->SetObjectArrayElement(result, 1, image);
    env->SetObjectArrayElement(result, 2, files);
    return result;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_SoundtrackManager_playlistRows(JNIEnv *env, jclass, jbyteArray image)
{
    AdsList list;
    if (!read_list(env, image, &list))
        return nullptr;
    size_t count = 0;
    for (const auto &group : list.group)
        count += group.size();
    const jclass string = env->FindClass("java/lang/String");
    const jclass stringArray = env->FindClass("[Ljava/lang/String;");
    if (!string || !stringArray)
        return nullptr;
    auto rows = env->NewObjectArray(count, stringArray, nullptr);
    if (!rows)
        return nullptr;
    size_t i = 0;
    for (int g = 0; g < ADS_GROUPS; ++g) {
        const std::string group = std::to_string(g);
        for (const auto &track : list.group[g]) {
            auto row = strings(env, string, std::array<std::string, 4>{group, track.file, track.title, track.artist});
            if (!row)
                return nullptr;
            env->SetObjectArrayElement(rows, i++, row);
            env->DeleteLocalRef(row);
        }
    }
    return rows;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_SoundtrackManager_slotNames(JNIEnv *env, jclass)
{
    std::array<std::string, ADS_GROUPS> names;
    for (int i = 0; i < ADS_GROUPS; ++i)
        names[i] = ads_group_event(i);
    const jclass string = env->FindClass("java/lang/String");
    return string ? strings(env, string, names) : nullptr;
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_gt3enhanced_android_SoundtrackManager_probeImport(JNIEnv *env, jclass, jint fd)
{
    struct stat st{};
    int file = fd;
    BgmFileInfo info;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > kMaxTrackBytes ||
        !bgm_probe(fd_read, &file, static_cast<uint32_t>(st.st_size), &info, false, true) || !info.frames ||
        info.kind == BgmKind::ads || (info.kind == BgmKind::mp3 && !probe_mp3(fd, st.st_size)))
        return nullptr;
    const jclass string = env->FindClass("java/lang/String");
    return string ? strings(env, string, track_fields(info.kind == BgmKind::wav ? "wav" : "mp3", info)) : nullptr;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_org_gt3enhanced_android_SoundtrackManager_editPlaylist(JNIEnv *env, jclass, jbyteArray image, jbyteArray baseline,
                                                            jint group, jint command, jint index, jint destination,
                                                            jobjectArray data)
{
    AdsList list;
    bool ordered = false;
    if (group < 0 || group >= ADS_GROUPS || !read_list(env, image, &list, &ordered))
        return nullptr;
    auto &tracks = list.group[group];
    const auto in_range = [&tracks](int i) { return i >= 0 && static_cast<size_t>(i) < tracks.size(); };
    const int length = data ? env->GetArrayLength(data) : 0;

    const auto action = static_cast<Command>(command);
    switch (action) {
    case Command::original: {
        AdsList stock;
        if (!read_list(env, baseline, &stock))
            return nullptr;
        tracks = std::move(stock.group[group]);
        break;
    }
    case Command::silence:
        tracks.clear();
        break;
    case Command::tags: {
        if (!in_range(index) || length != 1)
            return nullptr;
        auto row = static_cast<jobjectArray>(env->GetObjectArrayElement(data, 0));
        auto fields = string_fields<2>(env, row);
        env->DeleteLocalRef(row);
        auto &track = tracks[index];
        track.hasTitle = track.hasArtist = true;
        track.title = std::move(fields[0]);
        track.artist = std::move(fields[1]);
        break;
    }
    case Command::move:
        if (!in_range(index) || !in_range(destination))
            return nullptr;
        if (index < destination)
            std::rotate(tracks.begin() + index, tracks.begin() + index + 1, tracks.begin() + destination + 1);
        else if (index > destination)
            std::rotate(tracks.begin() + destination, tracks.begin() + index, tracks.begin() + index + 1);
        break;
    case Command::remove:
        if (!in_range(index))
            return nullptr;
        tracks.erase(tracks.begin() + index);
        break;
    case Command::assign:
    case Command::add: {
        if (length < 1 || (action == Command::assign && length != 1))
            return nullptr;
        AdsList stock;
        bool loadedStock = false;
        for (int i = 0; i < length; ++i) {
            auto row = static_cast<jobjectArray>(env->GetObjectArrayElement(data, i));
            auto track = make_track(string_fields<6>(env, row));
            env->DeleteLocalRef(row);
            if (track.file.empty() || !track.rate || !track.length)
                return nullptr;
            // Using a known disc song should also keep its title, artist and beat markers.
            if (!is_import(track.file)) {
                if (!loadedStock && !read_list(env, baseline, &stock))
                    return nullptr;
                loadedStock = true;
                const AdsListTrack *old = nullptr;
                for (const auto &stockGroup : stock.group) {
                    const auto found = std::find_if(stockGroup.begin(), stockGroup.end(), [&track](const AdsListTrack &t) {
                        return same_file(t.file, track.file);
                    });
                    if (found != stockGroup.end()) {
                        old = &*found;
                        break;
                    }
                }
                if (old)
                    track = *old;
            }
            const auto exists = std::find_if(tracks.begin(), tracks.end(), [&track](const AdsListTrack &t) {
                return same_file(t.file, track.file);
            });
            if (action == Command::assign) {
                if (tracks.size() != 1 || exists == tracks.end()) {
                    tracks.clear();
                    tracks.push_back(std::move(track));
                }
            } else if (exists == tracks.end()) {
                if (tracks.size() == 0x8000) // MusicEntry's playback order is a signed short.
                    return nullptr;
                tracks.push_back(std::move(track));
            }
        }
        break;
    }
    default:
        return nullptr;
    }
    if (group == ADS_GROUP_RACE_SONGS) {
        if (action == Command::original || action == Command::silence || tracks.empty())
            ordered = false;
        else if (action == Command::move && index != destination)
            ordered = true;
    }
    auto bytes = ads_list_image(list, nullptr, nullptr);
    if (ordered)
        bytes.insert(bytes.end(), kRaceOrderFooter.begin(), kRaceOrderFooter.end());
    return image_bytes(env, bytes.data(), bytes.size());
}
