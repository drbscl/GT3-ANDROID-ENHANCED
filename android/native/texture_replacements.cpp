#include "texture_replacements.h"
#include "texture_pack_image.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <limits.h>
#include <mutex>
#include <new>
#include <string_view>
#include <sys/stat.h>
#include <strings.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "engine/pgl/native/gs_tex_layout.h"
#include "engine/pgl/native/pgl_commands.h"
#include "platform/log.h"
#include "platform/settings.h"
#include "platform/settings_ini.h"

namespace android_textures {
namespace {
constexpr uint32_t kBlockMask = gstex::GS_MEM_BLOCKS - 1;
constexpr size_t kImageBudget = 96u << 20;
constexpr size_t kDumpBudget = 32u << 20;
constexpr GLenum kGlBc7 = 0x8E8C; // GL_COMPRESSED_RGBA_BPTC_UNORM_EXT

uint32_t rotate(uint32_t a, unsigned n) { return (a << n) | (a >> (32 - n)); }
uint32_t mix(uint32_t a)
{
    a = (a ^ (a >> 16)) * 0x85EBCA6Bu;
    a = (a ^ (a >> 13)) * 0xC2B2AE35u;
    return a ^ (a >> 16);
}

template<class Fn>
void for_blocks(uint32_t psm, uint32_t base, uint32_t bw, const gstex::Rect &r, const Fn &fn)
{
    const auto geom = gstex::psm_geom(psm);
    for (uint32_t y = r.y / geom.blockH * geom.blockH; y < r.y + r.h; y += geom.blockH)
        for (uint32_t x = r.x / geom.blockW * geom.blockW; x < r.x + r.w; x += geom.blockW)
            fn(gstex::block_number(psm, base, bw, x, y) & kBlockMask, x, y, geom);
}

unsigned layer(uint32_t psm)
{
    return psm == gstex::PSMT8H || psm == gstex::PSMT4HL || psm == gstex::PSMT4HH ? 1 : 0;
}

struct Source {
    std::string path;
    std::string cache;
    int kind;
};
using Index = std::unordered_map<uint64_t, Source>;

bool name_hash(const char *name, uint64_t &hash)
{
    hash = 0;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned c = static_cast<unsigned char>(name[i]);
        if (c >= '0' && c <= '9') c -= '0';
        else if ((c | 32) >= 'a' && (c | 32) <= 'f') c = (c | 32) - 'a' + 10;
        else return false;
        hash = (hash << 4) | c;
    }
    return true;
}

std::string hash_name(uint64_t hash)
{
    char name[17];
    std::snprintf(name, sizeof(name), "%08X%08X", unsigned(hash >> 32), unsigned(hash));
    return name;
}

uint64_t path_hash(std::string_view path)
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (unsigned char c : path)
        h = (h ^ c) * 0x100000001B3ull;
    return h;
}

void make_folders(const std::string &path)
{
    for (size_t i = 1; i < path.size(); ++i)
        if (path[i] == '/')
            mkdir(path.substr(0, i).c_str(), 0700);
    if (!path.empty())
        mkdir(path.c_str(), 0700);
}

std::string cache_name(const std::string &root, const std::string &path, const struct stat &st)
{
    const auto token = path_hash(path);
    char suffix[80];
    std::snprintf(suffix, sizeof(suffix), "%08X%08X-%llx-%llx-%lx.txp", unsigned(token >> 32), unsigned(token),
                  static_cast<unsigned long long>(st.st_size), static_cast<unsigned long long>(st.st_mtim.tv_sec),
                  static_cast<unsigned long>(st.st_mtim.tv_nsec));
    return root + '/' + suffix;
}

void list_files(const std::string &folder, const std::string &cache, unsigned depth, Index &index)
{
    DIR *dir = opendir(folder.c_str());
    if (!dir)
        return;
    while (const auto *ent = readdir(dir)) {
        const char *name = ent->d_name;
        if (name[0] == '.')
            continue;
        if (ent->d_type != DT_REG && ent->d_type != DT_DIR && ent->d_type != DT_UNKNOWN)
            continue;
        std::string path = folder + '/' + name;
        struct stat st;
        if (lstat(path.c_str(), &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 64) list_files(path, cache, depth + 1, index);
            continue;
        }
        if (!S_ISREG(st.st_mode))
            continue;
        uint64_t hash;
        if (!name_hash(name, hash))
            continue;
        const char *ext = std::strrchr(name + 16, '.');
        if (!ext)
            continue;
        int kind;
        if (strcasecmp(ext, ".dds") == 0) kind = 0;
        else if (strcasecmp(ext, ".png") == 0) kind = 1;
        else if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0) kind = 2;
        else continue;
        const auto it = index.find(hash);
        if (it != index.end() && (it->second.kind < kind || (it->second.kind == kind && it->second.path < path)))
            continue;
        std::string ready = cache.empty() ? std::string() : cache_name(cache, path, st);
        index.insert_or_assign(hash, Source{std::move(path), std::move(ready), kind});
    }
    closedir(dir);
}

GLuint upload_texture(const Image &im, GLint maxSide)
{
    if (!im.pixels || im.w > unsigned(maxSide) || im.h > unsigned(maxSide))
        return 0;
    GLuint id = 0;
    glGenTextures(1, &id);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, im.levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, im.levels - 1);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    const auto *px = im.pixels.get();
    for (uint32_t level = 0, w = im.w, h = im.h; level < im.levels;
         ++level, w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
        const auto bytes = level_bytes(w, h, im.format);
        if (im.format == ImageFormat::bc7)
            glCompressedTexImage2D(GL_TEXTURE_2D, level, kGlBc7, w, h, 0, bytes, px);
        else
            glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        px += bytes;
    }
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        glDeleteTextures(1, &id);
        pclog::write("textures: GLES rejected replacement %ux%u (0x%x)", im.w, im.h, error);
        return 0;
    }
    return id;
}
} // namespace

// Same frozen round, lane ordering and unsigned arithmetic as PC pgl_texrepl.cpp.
uint64_t content_hash(const uint32_t *px, uint32_t w, uint32_t h)
{
    constexpr uint32_t p1 = 0x9E3779B1u, p2 = 0x85EBCA77u, p3 = 0xC2B2AE3Du, p4 = 0x27D4EB2Fu, p5 = 0x165667B1u;
    uint32_t a = p1 ^ w, b = p2 ^ h, c = p3 + w * h, d = p4;
    const size_t n = size_t(w) * h;
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        a = rotate(a + px[i] * p2, 13) * p1;
        b = rotate(b + px[i + 1] * p2, 13) * p1;
        c = rotate(c + px[i + 2] * p2, 13) * p1;
        d = rotate(d + px[i + 3] * p2, 13) * p1;
    }
    for (; i < n; ++i) {
        const uint32_t next = rotate(a + px[i] * p2, 13) * p1;
        a = b;
        b = c;
        c = d;
        d = next;
    }
    const uint32_t lo = mix(rotate(a, 1) + rotate(b, 7) + rotate(c, 12) + rotate(d, 18) + uint32_t(n));
    const uint32_t hi = mix((a ^ rotate(b, 11)) * p3 + (c ^ rotate(d, 19)) * p4 + uint32_t(n) * p5);
    return uint64_t(hi) << 32 | lo;
}

void PaletteBlocks::add(uint32_t psm, uint32_t cpsm, uint32_t cbp, uint32_t csa)
{
    if (!gstex::psm_valid(psm) || !gstex::psm_indexed(psm) ||
        (cpsm != gstex::PSMCT32 && cpsm != gstex::PSMCT16 && cpsm != gstex::PSMCT16S))
        return;
    const bool t8 = psm == gstex::PSMT8 || psm == gstex::PSMT8H;
    const gstex::Rect rect{t8 ? 0 : (csa & 1) * 8, t8 ? 0 : ((csa >> 1) & 7) * 2,
                           t8 ? 16u : 8u, t8 ? 16u : 2u};
    for_blocks(cpsm, cbp & kBlockMask, 1, rect, [&](uint32_t b, auto, auto, auto) { bits[b >> 5] |= 1u << (b & 31); });
}

bool PaletteBlocks::contains(uint32_t b) const { return (bits[b >> 5] & (1u << (b & 31))) != 0; }

bool enabled()
{
    return settings::texture_dump() == settings::TextureDump::all ||
           (settings::texture_replace() && settings::texture_pack_count() != 0);
}

struct Replacements::State {
    struct Key {
        uintptr_t id;
        uint32_t base;
        bool operator==(const Key &other) const { return id == other.id && base == other.base; }
    };
    struct KeyHash {
        size_t operator()(const Key &key) const { return (key.id >> 3) ^ key.base * 0x9E3779B1u; }
    };
    struct Group {
        Key key;
        PaletteBlocks palette;
        uint32_t refs = 0;
    };
    struct Dump {
        uint64_t hash;
        uint32_t w, h;
        std::unique_ptr<uint32_t[]> pixels;
    };
    struct Ready { uint64_t hash; Image image; };
    struct Gpu {
        GLuint id;
        size_t bytes;
        uint64_t used;
    };

    std::array<std::array<Group *, gstex::GS_MEM_BLOCKS>, 2> owners{};
    std::unordered_map<Key, Group, KeyHash> groups;
    std::vector<uint32_t> cropped, masked;
    std::unordered_map<uint64_t, Gpu> gpu;
    uint64_t drawSerial = 0;
    size_t gpuBytes = 0;
    GLint maxSide = 0;
    bool bc7 = false;
    std::thread worker;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;
    size_t readyBytes = 0, dumpBytes = 0;
    std::deque<uint64_t> requests;
    std::deque<Ready> ready;
    std::deque<Dump> dumps;
    std::unordered_set<uint64_t> requested, dumped;
    std::atomic<bool> indexed{false};
    Index index;
    std::string dumpFolder;

    ~State()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            stop = true;
        }
        wake.notify_all();
        if (worker.joinable())
            worker.join();
        for (const auto &entry : gpu)
            if (entry.second.id) glDeleteTextures(1, &entry.second.id);
    }

    void mark(const pglr::CmdUpload &cmd, Group *group)
    {
        const gstex::Rect rect{uint32_t(cmd.dx), uint32_t(cmd.dy), uint32_t(cmd.w), uint32_t(cmd.h)};
        const unsigned lo = layer(cmd.dpsm), hi = cmd.dpsm == gstex::PSMCT24 || cmd.dpsm == gstex::PSMZ24 ? 0 : 1;
        for_blocks(cmd.dpsm, cmd.dbp, cmd.dbw, rect, [&](uint32_t b, auto, auto, auto) {
            for (unsigned i = lo; i <= hi; ++i) {
                auto &owner = owners[i][b];
                if (owner == group)
                    continue;
                if (owner && --owner->refs == 0)
                    groups.erase(owner->key);
                owner = group;
                if (group) ++group->refs;
            }
        });
    }

    void scan()
    {
        char path[PATH_MAX];
        if (settings::texture_dump() == settings::TextureDump::all) {
            settings::texture_root(path, sizeof(path));
            if (path[0]) {
                dumpFolder = std::string(path) + "dumps/";
                make_folders(dumpFolder);
            }
        }
        if (settings::texture_replace()) {
            const bool precache = settings::texture_precache();
            std::string cache;
            if (precache) {
                settings::texture_cache(path, sizeof(path));
                cache = path;
            }
            for (int i = 0, n = settings::texture_pack_count(); i < n; ++i) {
                settings::texture_pack(i, path, sizeof(path));
                if (!path[0]) continue;
                const std::string folder = path[0] == '/' ? path : settings_ini::game_dir() + path;
                const auto name = folder.substr(folder.find_last_of('/') + 1);
                const auto cacheDir = cache.empty() ? std::string() : cache + name;
                if (!cacheDir.empty()) make_folders(cacheDir);
                Index pack;
                list_files(folder, cacheDir, 0, pack);
                size_t winners = 0;
                for (auto &[hash, source] : pack)
                    if (index.try_emplace(hash, std::move(source)).second) ++winners;
                pclog::write("textures: %s: %zu matching files (%zu used)", folder.c_str(), pack.size(), winners);
            }
        }
        indexed.store(true, std::memory_order_release);
    }

    void run()
    {
        scan();
        auto preload = index.begin();
        if (!settings::texture_precache()) preload = index.end();
        for (;;) {
            const Source *source = nullptr;
            std::optional<uint64_t> request;
            Dump dump{};
            {
                std::unique_lock<std::mutex> lock(mutex);
                const auto canLoad = [&] { return !requests.empty() && readyBytes < kImageBudget; };
                wake.wait(lock, [&] { return stop || canLoad() || !dumps.empty() || preload != index.end(); });
                if (stop)
                    return;
                if (canLoad()) {
                    request = requests.front();
                    requests.pop_front();
                    source = &index.find(*request)->second;
                } else if (!dumps.empty()) {
                    dump = std::move(dumps.front());
                    dumps.pop_front();
                    dumpBytes -= size_t(dump.w) * dump.h * sizeof(uint32_t);
                    wake.notify_all();
                } else {
                    source = &(preload++)->second;
                }
            }
            if (dump.pixels) {
                if (dumpFolder.empty())
                    continue;
                const std::string filename = dumpFolder + hash_name(dump.hash) + ".png";
                struct stat st;
                if (stat(filename.c_str(), &st) != 0 && !write_dump(filename, dump.pixels.get(), dump.w, dump.h))
                    pclog::write("textures: could not write dump %s", filename.c_str());
            } else {
                Image image;
                // A prepared file need not be read again until a draw asks for it.
                struct stat st;
                if (!request && (source->cache.empty() || stat(source->cache.c_str(), &st) == 0))
                    continue;
                if (!load_image(source->path, source->cache, source->kind == 0, bc7 && request.has_value(), image)) {
                    image = {};
                    if (request) pclog::write("textures: unsupported or invalid replacement %s", source->path.c_str());
                }
                if (request) {
                    const std::lock_guard<std::mutex> lock(mutex);
                    readyBytes += image.bytes;
                    ready.push_back({*request, std::move(image)});
                }
            }
        }
    }

    void dump(uint64_t hash, const uint32_t *px, uint32_t w, uint32_t h)
    {
        if (!dumped.insert(hash).second)
            return;
        const auto count = size_t(w) * h;
        const auto bytes = count * sizeof(uint32_t);
        auto copy = std::unique_ptr<uint32_t[]>(new (std::nothrow) uint32_t[count]);
        if (!copy) return;
        std::memcpy(copy.get(), px, bytes);
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait(lock, [&] { return dumpBytes + bytes <= kDumpBudget; });
        dumpBytes += bytes;
        dumps.push_back({hash, w, h, std::move(copy)});
        wake.notify_all();
    }
};

Replacements::Replacements() = default;
Replacements::~Replacements() = default;

void Replacements::transfer(const pglr::CmdUpload &upload)
{
    if (state_) state_->mark(upload, nullptr);
}

void Replacements::group(uintptr_t id, uint32_t base, const PaletteBlocks &palette,
                         const pglr::CmdUpload *uploads, uint32_t count)
{
    if (!state_) state_ = std::make_unique<State>();
    State::Key key{id, base};
    auto &group = state_->groups.try_emplace(key, State::Group{key, palette}).first->second;
    group.palette = palette;
    for (uint32_t i = 0; i < count; ++i)
        state_->mark(uploads[i], &group);
    if (!group.refs) state_->groups.erase(key);
}

const PaletteBlocks *Replacements::owner(const gstex::Tex0 &format) const
{
    if (!state_)
        return nullptr;
    const auto *group = state_->owners[layer(format.psm)][format.tbp0 & kBlockMask];
    return group ? &group->palette : nullptr;
}

void Replacements::begin_frame()
{
    if (!enabled())
        return;
    if (!state_) state_ = std::make_unique<State>();
    auto &s = *state_;
    if (!s.worker.joinable()) {
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &s.maxSide);
        GLint n = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (GLint i = 0; i < n; ++i) {
            const auto *ext = reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS, i));
            if (ext && std::strcmp(ext, "GL_EXT_texture_compression_bptc") == 0) {
                s.bc7 = true;
                break;
            }
        }
        s.worker = std::thread([&s] { s.run(); });
    }
    // Keep texture creation and eviction outside draw execution and rate-limit
    // GL uploads to two per frame; the game keeps its originals meanwhile.
    for (unsigned i = 0; i < 2; ++i) {
        State::Ready ready;
        {
            const std::lock_guard<std::mutex> lock(s.mutex);
            if (s.ready.empty()) break;
            ready = std::move(s.ready.front());
            s.ready.pop_front();
            s.readyBytes -= ready.image.bytes;
            s.requested.erase(ready.hash);
        }
        s.wake.notify_one();
        if (ready.image.pixels) {
            while (s.gpuBytes && s.gpuBytes + ready.image.bytes > kImageBudget) {
                auto oldest = s.gpu.end();
                for (auto it = s.gpu.begin(); it != s.gpu.end(); ++it)
                    if (it->second.id && (oldest == s.gpu.end() || it->second.used < oldest->second.used)) oldest = it;
                if (oldest == s.gpu.end()) break;
                s.gpuBytes -= oldest->second.bytes;
                glDeleteTextures(1, &oldest->second.id);
                s.gpu.erase(oldest);
            }
        }
        const GLuint id = upload_texture(ready.image, s.maxSide);
        const size_t bytes = id ? ready.image.bytes : 0;
        s.gpuBytes += bytes;
        s.gpu.emplace(ready.hash, State::Gpu{id, bytes, ++s.drawSerial});
    }
}

std::optional<uint64_t> Replacements::observe(const gstex::Tex0 &format, const gstex::Rect &r,
                                              const uint32_t *pixels, const PaletteBlocks &palette,
                                              bool isolatedSource, uint32_t emptyPixel)
{
    if (!state_ || !state_->worker.joinable()) return std::nullopt;
    auto &s = *state_;
    const auto width = format.width(), height = format.height();
    if (r.x >= width || r.y >= height || r.w > width - r.x || r.h > height - r.y)
        return std::nullopt;
    const size_t count = size_t(r.w) * r.h;
    const uint32_t *original = pixels;
    auto copy_original = [&] {
        s.cropped.resize(count);
        for (uint32_t y = 0; y < r.h; ++y)
            std::memcpy(s.cropped.data() + size_t(y) * r.w, pixels + size_t(y + r.y) * width + r.x, r.w * 4);
        original = s.cropped.data();
    };
    if (r.x || r.y || r.w != width || r.h != height)
        copy_original();
    auto fill = [&](uint32_t *target, uint32_t x, uint32_t y, const gstex::PsmGeom &g, uint32_t color) {
        const uint32_t x0 = std::max(x, r.x), y0 = std::max(y, r.y);
        const uint32_t x1 = std::min(x + g.blockW, r.x + r.w), y1 = std::min(y + g.blockH, r.y + r.h);
        for (uint32_t cy = y0; cy < y1; ++cy)
            std::fill_n(target + size_t(cy - r.y) * r.w + x0 - r.x, x1 - x0, color);
    };
    if (!isolatedSource) {
        const auto &owners = s.owners[layer(format.psm)];
        const auto *owner = owners[format.tbp0 & kBlockMask];
        for_blocks(format.psm, format.tbp0, format.tbw, r, [&](auto block, auto x, auto y, const auto &g) {
            if (owners[block] != owner) {
                if (original == pixels) copy_original();
                fill(s.cropped.data(), x, y, g, emptyPixel);
            }
        });
    }
    const uint32_t *hashPixels = original;
    for_blocks(format.psm, format.tbp0, format.tbw, r, [&](auto block, auto x, auto y, const auto &g) {
        if (palette.contains(block)) {
            if (hashPixels == original) {
                s.masked.assign(original, original + count);
                hashPixels = s.masked.data();
            }
            fill(s.masked.data(), x, y, g, 0);
        }
    });
    const auto hash = content_hash(hashPixels, r.w, r.h);
    if (settings::texture_dump() == settings::TextureDump::all)
        s.dump(hash, original, r.w, r.h);
    return hash;
}

GLuint Replacements::lookup(uint64_t hash)
{
    if (!state_ || !settings::texture_replace()) return 0;
    auto &s = *state_;
    const auto found = s.gpu.find(hash);
    if (found != s.gpu.end()) {
        if (found->second.id) found->second.used = ++s.drawSerial;
        return found->second.id;
    }
    if (s.indexed.load(std::memory_order_acquire) && s.index.count(hash)) {
        const std::lock_guard<std::mutex> lock(s.mutex);
        if (s.requested.insert(hash).second) {
            s.requests.push_back(hash);
            s.wake.notify_one();
        }
    }
    return 0;
}

} // namespace android_textures
