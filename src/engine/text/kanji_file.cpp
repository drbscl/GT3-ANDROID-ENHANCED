#include "engine/text/kanji_file.h"

#include "engine/pgl/G001_flare.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace {
struct Header {
    uint32_t magic, self, extra, unused;
    uint16_t count, palettes;
    uint32_t fonts, cluts;
};
struct Record {
    uint16_t lo, hi;
    uint32_t data;
    int32_t bytes;
    uint16_t w, h;
    uint32_t map, extra;
};
static_assert(sizeof(Header) == 0x1c && sizeof(Record) == 0x18);

struct Storage {
    KanjiFontFile file;
    void *original;
};

bool range(size_t len, uint32_t offset, size_t count, size_t alignment = 1)
{
    return offset >= sizeof(Header) && offset % alignment == 0 && offset <= len && count <= len - offset;
}

template <typename T> T read(const uint8_t *bytes)
{
    T value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool check_record(const uint8_t *file, size_t len, uint32_t offset)
{
    if (!range(len, offset, sizeof(Record), 4))
        return false;
    const auto r = read<Record>(file + offset);
    if (r.lo > r.hi || !r.w || !r.h || r.bytes <= 0 || size_t(r.bytes) < (size_t(r.w) * r.h + 1) / 2 ||
        !range(len, r.data, size_t(r.bytes)) ||
        !range(len, r.map, (size_t(r.hi - r.lo) + 1) * sizeof(uint16_t), 2) ||
        (r.extra && !range(len, r.extra, 1)))
        return false;
    uint16_t last = 0;
    for (size_t i = 0; i <= size_t(r.hi - r.lo); ++i)
        last = std::max(last, read<uint16_t>(file + r.map + i * sizeof(uint16_t)));
    return size_t(last) < (len - r.data) / size_t(r.bytes);
}
} // namespace

KanjiFontFile *kanji_file_decode(void *bytes, size_t length, void *(*alloc)(size_t))
{
    if (!bytes || length < sizeof(Header))
        return nullptr;
    const auto *raw = static_cast<const uint8_t *>(bytes);
    const auto head = read<Header>(raw);
    if (head.magic != 0x494a4e4b || head.self || !head.count || !head.palettes ||
        !range(length, head.fonts, size_t(head.count) * sizeof(uint32_t), 4) ||
        !range(length, head.cluts, size_t(head.palettes) * 16 * sizeof(uint32_t), 4) ||
        (head.extra && !range(length, head.extra, 1)))
        return nullptr;
    const auto offset_at = [&](size_t i) { return read<uint32_t>(raw + head.fonts + i * sizeof(uint32_t)); };
    if (!offset_at(0))
        return nullptr;
    for (size_t i = 0; i < head.count; ++i) {
        const auto offset = offset_at(i);
        if (offset && !check_record(raw, length, offset))
            return nullptr;
    }

    void *memory = alloc(sizeof(Storage) + size_t(head.count) * (sizeof(KanjiFont *) + sizeof(KanjiFont)));
    if (!memory)
        return nullptr;
    auto *storage = new (memory) Storage{};
    auto **fonts = reinterpret_cast<KanjiFont **>(storage + 1);
    auto *records = reinterpret_cast<KanjiFont *>(fonts + head.count);
    auto &file = storage->file;
    storage->original = bytes;
    file.magic = head.magic;
    file.self = &file;
    file.unk_08 = head.extra ? static_cast<uint8_t *>(bytes) + head.extra : nullptr;
    file.unk_0C = head.unused;
    file.count = head.count;
    file.unk_12 = head.palettes;
    file.fonts = fonts;
    file.cluts = reinterpret_cast<const u32 *>(raw + head.cluts);
    for (size_t i = 0; i < head.count; ++i) {
        const auto offset = offset_at(i);
        if (!offset) {
            fonts[i] = nullptr;
            continue;
        }
        const auto r = read<Record>(raw + offset);
        fonts[i] = new (records + i) KanjiFont{r.lo, r.hi, raw + r.data, r.bytes, r.w, r.h,
                                               reinterpret_cast<const u16 *>(raw + r.map),
                                               r.extra ? raw + r.extra : nullptr};
    }
    return &file;
}

void kanji_file_release(KanjiFontFile *file, void (*free_block)(void *))
{
    if (file) {
        auto *storage = reinterpret_cast<Storage *>(file);
        free_block(storage->original);
        free_block(storage);
    }
}
