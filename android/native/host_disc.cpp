/* Android's read-only host:data drive. The document provider stays open
 * through disc_image; no filesystem path or extracted copy is needed. */
#include "platform/host_file.h"
#include "platform/disc_image.h"
#include "platform/host_toc.h"

#include <array>
#include <climits>
#include <mutex>
#include <string_view>

namespace {

constexpr size_t kOpenFiles = 256;
std::array<const disc_image::File *, kOpenFiles> handles;
std::mutex handleMutex;

std::string normalize(std::string_view path)
{
    std::string key(path);
    for (char &c : key) {
        if (c == '/')
            c = '\\';
        else if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    }
    return key;
}

std::string relative(std::string_view path)
{
    auto key = normalize(path);
    if (key.compare(0, 5, "host:") == 0)
        key.erase(0, 5);
    while (!key.empty() && key.back() == '\\')
        key.pop_back();
    return key;
}

const disc_image::File *lookup(const char *path)
{
    const auto key = relative(path);
    if (key.compare(0, 5, "data\\") != 0)
        return nullptr;
    return disc_image::find(key.substr(5));
}

const disc_image::File *entry(int fd)
{
    if (fd < 0 || static_cast<size_t>(fd) >= handles.size())
        return nullptr;
    std::lock_guard<std::mutex> lock(handleMutex);
    return handles[fd];
}

void add_to_toc(host_toc::Node &root, const disc_image::File &file)
{
    host_toc::Node *current = &root;
    std::string_view remainder = file.rel;
    for (;;) {
        const size_t sep = remainder.find('\\');
        const auto component = remainder.substr(0, sep);
        const auto key = normalize(component);
        const bool dir = sep != std::string_view::npos;
        auto &children = current->children;
        const auto match = std::find_if(children.begin(), children.end(), [&](const host_toc::Node &node) {
            return node.name.size() == key.size() && std::equal(node.name.begin(), node.name.end(), key.begin(),
                [](char a, char b) { return (a >= 'A' && a <= 'Z' ? a + 'a' - 'A' : a) == b; });
        });
        if (match == children.end()) {
            children.push_back({std::string(component), dir, dir ? 0 : file.size, {}, 0});
            current = &children.back();
        } else {
            if (match->dir != dir)
                return;
            current = &*match;
        }
        if (!dir)
            return;
        remainder.remove_prefix(sep + 1);
    }
}

} // namespace

extern "C" {

int host_file_open(const char *path)
{
    const auto *file = lookup(path);
    if (!file)
        return -1;
    std::lock_guard<std::mutex> lock(handleMutex);
    const auto slot = std::find(handles.begin(), handles.end(), nullptr);
    if (slot == handles.end())
        return -1;
    *slot = file;
    return static_cast<int>(slot - handles.begin());
}

int host_file_present(const char *path) { return lookup(path) != nullptr; }
// The virtual drive has no underlying path or cross-process file sharing.
unsigned host_file_held() { return 0; }
int host_file_full_path(const char *, char *, uint32_t) { return -1; }
int host_file_full_path_w(const char *, wchar_t *, uint32_t) { return -1; }
void host_file_quiet(int) {} // The virtual drive does not log each open.
int host_file_create(const char *) { return -1; }
int host_file_write_at(int, uint64_t, const void *, uint32_t) { return -1; }

void host_file_close(int fd)
{
    if (fd < 0 || static_cast<size_t>(fd) >= handles.size())
        return;
    std::lock_guard<std::mutex> lock(handleMutex);
    handles[fd] = nullptr;
}

int64_t host_file_size(int fd)
{
    const auto *file = entry(fd);
    return file ? static_cast<int64_t>(file->size) : -1;
}

int host_file_read_at(int fd, uint64_t offset, void *buf, uint32_t bytes)
{
    const auto *file = entry(fd);
    if (!file)
        return -1;
    if (offset >= file->size || !bytes)
        return 0;
    bytes = std::min({bytes, static_cast<uint32_t>(file->size - offset), static_cast<uint32_t>(INT_MAX)});
    if (file->packed) {
        const auto unpacked = disc_image::unpacked(*file);
        if (!unpacked)
            return -1;
        std::memcpy(buf, unpacked->data() + offset, bytes);
    } else if (!disc_image::read(*file, offset, buf, bytes)) {
        return -1;
    }
    return static_cast<int>(bytes);
}

void host_file_list(const char *path, void (*fn)(const char *, void *), void *arg)
{
    auto prefix = relative(path);
    if (prefix == "data") {
        prefix.clear();
    } else if (prefix.compare(0, 5, "data\\") == 0) {
        prefix.erase(0, 5);
        prefix += '\\';
    } else {
        return;
    }
    for (const auto &file : disc_image::files()) {
        if (file.rel.find('\\', prefix.size()) == std::string::npos &&
            normalize(file.rel).compare(0, prefix.size(), prefix) == 0)
            fn(file.rel.c_str() + prefix.size(), arg);
    }
}

uint8_t *host_file_toc(const char *path, void *(*alloc)(uint32_t), uint32_t *size)
{
    *size = 0;
    if (!disc_image::mounted() || relative(path) != "data")
        return nullptr;
    host_toc::Node root;
    root.dir = true;
    for (const auto &file : disc_image::files())
        add_to_toc(root, file);
    host_toc::sort(root);
    return host_toc::build(root, alloc, size);
}

} // extern "C"
