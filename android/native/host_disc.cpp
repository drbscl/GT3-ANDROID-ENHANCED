/* Android host:data: app-private overlays on a read-only mounted disc. */
#include "host_disc_android.h"
#include "host_mod_profile.h"

#include "platform/host_file.h"
#include "platform/disc_image.h"
#include "platform/host_toc.h"
#include "platform/log.h"
#include "platform/settings.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <climits>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>

namespace {

constexpr size_t kOpenFiles = 256;
constexpr unsigned kMaxDepth = 64;

struct LooseFile {
    std::string rel;
    std::string full;
    uint32_t size;
};
using Layer = std::map<std::string, LooseFile, std::less<>>;
Layer mods;
Layer localData;
std::string tracksDir;

struct Handle {
    std::mutex mutex;
    int local = -1;
    uint64_t size = 0;
    const disc_image::File *disc = nullptr;
    std::shared_ptr<const std::vector<uint8_t>> unpacked;
};
std::array<Handle, kOpenFiles> handles;
std::array<bool, kOpenFiles> used;
std::mutex handleMutex;
thread_local bool quiet;

char fold(char c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

bool iequal(std::string_view left, std::string_view right)
{
    return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(),
            [](char a, char b) { return fold(a) == fold(b); });
}

bool separator(char c) { return c == '/' || c == '\\'; }

std::string normalize(std::string_view path)
{
    std::string key(path);
    for (char &c : key)
        c = separator(c) ? '\\' : fold(c);
    return key;
}

std::string_view relative(const char *path)
{
    std::string_view rel(path);
    if (iequal(rel.substr(0, 5), "host:"))
        rel.remove_prefix(5);
    else if (iequal(rel.substr(0, 6), "host0:"))
        rel.remove_prefix(6);
    while (!rel.empty() && separator(rel.front()))
        rel.remove_prefix(1);
    while (!rel.empty() && separator(rel.back()))
        rel.remove_suffix(1);
    return rel;
}

bool data_key(const char *path, std::string &key)
{
    const auto rel = relative(path);
    if (!iequal(rel.substr(0, 4), "data"))
        return false;
    if (rel.size() == 4)
        return true;
    if (!separator(rel[4]))
        return false;
    key = normalize(rel.substr(5));
    return true;
}

bool ends_with_gz(std::string_view key)
{
    return key.size() > 3 && iequal(key.substr(key.size() - 3), ".gz");
}

bool regular(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

std::string child_directory(const std::string &parent, std::string_view name)
{
    if (parent.empty())
        return {};
    std::string path = parent + '/';
    path += name;
    struct stat st;
    if (lstat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
        return {};
    return path;
}

bool safe_scope(std::string_view key)
{
    return !key.empty() && key != "." && key != ".." && std::all_of(key.begin(), key.end(), [](char c) {
        return ('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') || ('0' <= c && c <= '9') ||
               c == '-' || c == '_' || c == '.';
    });
}

bool soundtrack_path(const char *path, std::string &full)
{
    // Neither arbitrary system paths nor other disc scopes are host drives.
    const std::string_view name(path);
    constexpr std::string_view prefix = "host:soundtrack/";
    if (tracksDir.empty() || name.substr(0, prefix.size()) != prefix)
        return false;
    const auto leaf = name.substr(prefix.size());
    if (leaf.size() != 40 || (leaf.substr(36) != ".wav" && leaf.substr(36) != ".mp3"))
        return false;
    for (size_t i = 0; i < 36; ++i) {
        const bool hyphen = i == 8 || i == 13 || i == 18 || i == 23;
        if (hyphen ? leaf[i] != '-' : !android_host::hex_digit(leaf[i]))
            return false;
    }
    full = tracksDir + '/';
    full += leaf;
    return true;
}

void scan(Layer &layer, const std::string &folder, const std::string &prefix, unsigned depth, bool mod)
{
    if (folder.empty() || depth > kMaxDepth)
        return;
    DIR *dir = opendir(folder.c_str());
    if (!dir)
        return;
    std::vector<std::string> names;
    while (const dirent *ent = readdir(dir)) {
        const std::string_view name(ent->d_name);
        if (name == "." || name == ".." || name.find('\\') != name.npos ||
            iequal(name, "desktop.ini") || iequal(name, "Thumbs.db") || name == ".DS_Store" ||
            (depth == 0 && mod && (iequal(name, "mod.txt") || iequal(name, "mod.png"))))
            continue;
        names.emplace_back(name);
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    for (const auto &name : names) {
        std::string full = folder + '/' + name;
        struct stat st;
        if (lstat(full.c_str(), &st) != 0)
            continue;
        std::string rel = prefix + name;
        if (S_ISDIR(st.st_mode))
            scan(layer, full, rel + '\\', depth + 1, mod);
        else if (S_ISREG(st.st_mode) && st.st_size >= 0) {
            const auto size = static_cast<uint32_t>(std::min<uint64_t>(st.st_size, UINT32_MAX));
            auto key = normalize(rel);
            layer.try_emplace(std::move(key), LooseFile{std::move(rel), std::move(full), size});
        }
    }
}

void load_mods(const std::string &root)
{
    if (root.empty())
        return;
    for (const auto &mod : android_host::read_mods()) {
        if (!mod.enabled)
            continue;
        const auto folder = child_directory(child_directory(root, mod.id), "data");
        if (folder.empty())
            pclog::write("mods: %s is missing; left out", mod.id.c_str());
        else
            scan(mods, folder, "", 0, true);
    }
}

const LooseFile *find(const Layer &layer, std::string_view key)
{
    const auto it = layer.find(key);
    return it == layer.end() ? nullptr : &it->second;
}

bool packed_suppressed(std::string_view key)
{
    // An exact mod .gz (even from a lower enabled mod) wins. Otherwise a
    // mod's plain copy must not be displaced by lower layers' packed copy.
    return ends_with_gz(key) && find(mods, key.substr(0, key.size() - 3));
}

int open_local(const char *path, uint64_t &size)
{
    const int fd = TEMP_FAILURE_RETRY(open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        close(fd);
        return -1;
    }
    size = st.st_size;
    return fd;
}

int attach(int local, uint64_t size, const disc_image::File *disc)
{
    std::lock_guard<std::mutex> lock(handleMutex);
    const auto free = std::find(used.begin(), used.end(), false);
    if (free == used.end()) {
        if (local >= 0)
            close(local);
        return -1;
    }
    const auto i = static_cast<size_t>(free - used.begin());
    auto &handle = handles[i];
    std::lock_guard<std::mutex> fileLock(handle.mutex);
    handle.local = local;
    handle.size = size;
    handle.disc = disc;
    *free = true;
    return static_cast<int>(i);
}

Handle *entry(int fd)
{
    return fd >= 0 && static_cast<size_t>(fd) < handles.size() ? &handles[fd] : nullptr;
}

bool file_log() { return !quiet && settings::debug_file_log(); }

int attach_file(const char *path, int fd, uint64_t size, const disc_image::File *disc, const char *source,
                const char *full)
{
    const int result = attach(fd, size, disc);
    if (file_log()) {
        if (result < 0)
            pclog::write("file: %s could not be opened (host handle table full)", path);
        else
            pclog::write("file: %s (%llu bytes, %s%s%s)", path, static_cast<unsigned long long>(size), source,
                         full ? ": " : "", full ? full : "");
    }
    return result;
}

int copy_path(const std::string &path, char *out, uint32_t size)
{
    if (path.size() >= size)
        return -1;
    std::memcpy(out, path.c_str(), path.size() + 1);
    return 0;
}

void add_to_toc(host_toc::Node &root, std::string_view rel, uint32_t size)
{
    if (ends_with_gz(rel) || iequal(rel, "gt3pc_install.txt"))
        return;
    auto *current = &root;
    std::string_view remainder = rel;
    for (;;) {
        const size_t sep = remainder.find('\\');
        const auto name = remainder.substr(0, sep);
        const bool dir = sep != remainder.npos;
        auto &children = current->children;
        const auto match = std::find_if(children.begin(), children.end(), [&](const host_toc::Node &node) {
            return iequal(name, node.name);
        });
        if (match == children.end()) {
            children.push_back({std::string(name), dir, dir ? 0 : size, {}, 0});
            current = &children.back();
        } else {
            if (match->dir != dir) {
                pclog::write("data: %.*s conflicts with an existing %s; left out of TOC",
                             static_cast<int>(rel.size()), rel.data(), match->dir ? "directory" : "file");
                return;
            }
            current = &*match;
        }
        if (!dir) {
            current->size = size;
            return;
        }
        remainder.remove_prefix(sep + 1);
    }
}

void list_layer(const Layer &layer, const std::string &prefix, bool mod, void (*fn)(const char *, void *), void *arg)
{
    for (auto it = layer.lower_bound(prefix); it != layer.end() && it->first.compare(0, prefix.size(), prefix) == 0;
         ++it) {
        if (it->first.find('\\', prefix.size()) == std::string::npos &&
            (mod || (!find(mods, it->first) && !packed_suppressed(it->first))))
            fn(it->second.rel.c_str() + prefix.size(), arg);
    }
}

} // namespace

void android_host::configure(const char *filesDir, const char *discScope)
{
    mods.clear();
    localData.clear();
    tracksDir.clear();
    std::string root(filesDir);
    while (!root.empty() && root.back() == '/')
        root.pop_back();
    load_mods(child_directory(root, "mods"));
    if (discScope && safe_scope(discScope)) {
        scan(localData, child_directory(child_directory(root, "host-data"), discScope), "", 0, false);
        tracksDir = child_directory(child_directory(child_directory(root, "soundtracks"), discScope), "tracks");
    }
}

extern "C" {

int host_file_open(const char *path)
{
    uint64_t size;
    std::string key;
    if (soundtrack_path(path, key)) {
        const int fd = open_local(key.c_str(), size);
        if (fd >= 0)
            return attach_file(path, fd, size, nullptr, "soundtrack", key.c_str());
    } else if (data_key(path, key) && !key.empty()) {
        const auto *mod = find(mods, key);
        if (mod) {
            const int fd = open_local(mod->full.c_str(), size);
            if (fd >= 0)
                return attach_file(path, fd, size, nullptr, "mod", mod->full.c_str());
        }
        if (mod || !packed_suppressed(key)) {
            if (const auto *local = find(localData, key)) {
                const int fd = open_local(local->full.c_str(), size);
                if (fd >= 0)
                    return attach_file(path, fd, size, nullptr, "private data", local->full.c_str());
            }
            if (const auto *disc = disc_image::find(key))
                return attach_file(path, -1, disc->size, disc, disc->packed ? "disc, packed" : "disc", nullptr);
        }
    }
    if (file_log())
        pclog::write("file: %s missing", path);
    return -1;
}

int host_file_present(const char *path)
{
    std::string key;
    if (soundtrack_path(path, key))
        return regular(key.c_str());
    if (!data_key(path, key) || key.empty())
        return 0;
    const auto *mod = find(mods, key);
    if (mod && regular(mod->full.c_str()))
        return 1;
    if (!mod && packed_suppressed(key))
        return 0;
    const auto *local = find(localData, key);
    return (local && regular(local->full.c_str())) || disc_image::find(key);
}

unsigned host_file_held() { return 0; }

int host_file_full_path(const char *path, char *out, uint32_t size)
{
    std::string key;
    if (soundtrack_path(path, key))
        return regular(key.c_str()) ? copy_path(key, out, size) : -1;
    if (!data_key(path, key) || key.empty())
        return -1;
    const auto *mod = find(mods, key);
    if (mod && regular(mod->full.c_str()))
        return copy_path(mod->full, out, size);
    if (!mod && packed_suppressed(key))
        return -1;
    const auto *local = find(localData, key);
    return local && regular(local->full.c_str()) ? copy_path(local->full, out, size) : -1;
}

int host_file_full_path_w(const char *, wchar_t *, uint32_t) { return -1; }
void host_file_quiet(int on) { quiet = on != 0; }

int host_file_create(const char *path)
{
    if (file_log())
        pclog::write("file: %s could not be written (read-only Android host drive)", path);
    return -1;
}

int host_file_write_at(int, uint64_t, const void *, uint32_t) { return -1; }

void host_file_close(int fd)
{
    auto *handle = entry(fd);
    if (!handle)
        return;
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->local < 0 && !handle->disc)
            return;
        if (handle->local >= 0)
            close(handle->local);
        handle->local = -1;
        handle->disc = nullptr;
        handle->unpacked.reset();
    }
    std::lock_guard<std::mutex> lock(handleMutex);
    used[fd] = false;
}

int64_t host_file_size(int fd)
{
    auto *handle = entry(fd);
    if (!handle)
        return -1;
    std::lock_guard<std::mutex> lock(handle->mutex);
    return handle->local >= 0 || handle->disc ? static_cast<int64_t>(handle->size) : -1;
}

int host_file_read_at(int fd, uint64_t offset, void *buf, uint32_t bytes)
{
    auto *handle = entry(fd);
    if (!handle)
        return -1;
    std::lock_guard<std::mutex> lock(handle->mutex);
    if (handle->local < 0 && !handle->disc)
        return -1;
    if (offset >= handle->size || !bytes)
        return 0;
    bytes = static_cast<uint32_t>(std::min<uint64_t>({bytes, handle->size - offset, INT_MAX}));
    if (handle->local >= 0) {
        auto *out = static_cast<uint8_t *>(buf);
        uint32_t done = 0;
        while (done < bytes) {
            const ssize_t read = TEMP_FAILURE_RETRY(
                    pread(handle->local, out + done, bytes - done, static_cast<off_t>(offset + done)));
            if (read < 0)
                return done ? static_cast<int>(done) : -1;
            if (read == 0)
                break;
            done += static_cast<uint32_t>(read);
        }
        return static_cast<int>(done);
    }
    const auto &disc = *handle->disc;
    if (disc.packed) {
        if (!handle->unpacked)
            handle->unpacked = disc_image::unpacked(disc);
        if (!handle->unpacked)
            return -1;
        std::memcpy(buf, handle->unpacked->data() + offset, bytes);
    } else if (!disc_image::read(disc, offset, buf, bytes)) {
        return -1;
    }
    return static_cast<int>(bytes);
}

void host_file_list(const char *path, void (*fn)(const char *, void *), void *arg)
{
    std::string prefix;
    if (!data_key(path, prefix))
        return;
    if (!prefix.empty())
        prefix += '\\';
    list_layer(mods, prefix, true, fn, arg);
    list_layer(localData, prefix, false, fn, arg);
    for (const auto &file : disc_image::files()) {
        if (file.rel.size() <= prefix.size() || file.rel.find('\\', prefix.size()) != std::string::npos ||
            !iequal(std::string_view(file.rel).substr(0, prefix.size()), prefix))
            continue;
        if (!mods.empty() || !localData.empty()) {
            const auto key = normalize(file.rel);
            if (find(mods, key) || find(localData, key) || packed_suppressed(key))
                continue;
        }
        fn(file.rel.c_str() + prefix.size(), arg);
    }
}

uint8_t *host_file_toc(const char *path, void *(*alloc)(uint32_t), uint32_t *size)
{
    *size = 0;
    std::string key;
    if (!disc_image::mounted() || !data_key(path, key) || !key.empty())
        return nullptr;
    host_toc::Node root;
    root.dir = true;
    for (const auto &file : disc_image::files())
        add_to_toc(root, file.rel, file.size);
    for (const auto &file : localData)
        add_to_toc(root, file.second.rel, file.second.size);
    for (const auto &file : mods)
        add_to_toc(root, file.second.rel, file.second.size);
    host_toc::sort(root);
    return host_toc::build(root, alloc, size);
}

} // extern "C"
