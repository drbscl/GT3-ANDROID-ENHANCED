#include "engine/pgl/tex1_file.h"

#include "engine/pgl/G001_flare.h"
#include "engine/pgl/native/gs_tex_format.h"

#include <cmath>
#include <cstring>
#include <new>

namespace {
constexpr size_t kDiskHeaderSize = 0x30;
constexpr uint32_t kMagic = 0x31786554;
constexpr size_t kMaxMetadataSize = 64u << 20;

template<class T> T scalar(const uint8_t *p)
{
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

struct Arena {
    uint8_t *mem;
    size_t capacity;
    size_t used = 0;

    template<class T> bool reserve(T *&out, size_t count) {
        const auto aligned = (used + alignof(T) - 1) & ~(alignof(T) - 1);
        if (aligned > capacity || count > (capacity - aligned) / sizeof(T))
            return false;
        out = mem ? reinterpret_cast<T *>(mem + aligned) : nullptr;
        used = aligned + count * sizeof(T);
        return true;
    }
};

size_t materialize(Arena &a, uint8_t *bytes, size_t length, size_t offset)
{
    if (!bytes || offset > length || length - offset < kDiskHeaderSize)
        return 0;
    const auto *h = bytes + offset;
    const auto self = scalar<uint32_t>(h + 4);
    if (scalar<uint32_t>(h) != kMagic || self > offset)
        return 0;
    const size_t base = offset - self;
    const auto field = [bytes, base, avail = length - base](uint32_t p, size_t n) -> uint8_t * {
        return p && p <= avail && n <= avail - p ? bytes + base + p : nullptr;
    };
    const auto at = [&field](const uint8_t *record, size_t word, size_t n) {
        return field(scalar<uint32_t>(record + word), n);
    };
    auto *extra = at(h, 8, 1);
    if (!extra && scalar<uint32_t>(h + 8))
        return 0;
    const auto nTex = scalar<uint16_t>(h + 0x14);
    const auto nXfer = scalar<uint16_t>(h + 0x16);
    const auto *t = at(h, 0x18, size_t(nTex) * 0x28);
    const auto *x = at(h, 0x1c, size_t(nXfer) * 0x0c);
    if ((nTex && !t) || (nXfer && !x))
        return 0;
    Tex1Image *img;
    GsTexRegs *regs;
    Tex1Xfer *transfers;
    uintptr_t *variations = nullptr;
    ClutAnimTable *anim = nullptr;
    if (!a.reserve(img, 1) || !a.reserve(regs, nTex) || !a.reserve(transfers, nXfer))
        return 0;
    for (unsigned i = 0; i < nXfer; ++i, x += 0x0c) {
        const unsigned format = x[7];
        const auto w = scalar<uint16_t>(x + 8);
        const auto height = scalar<uint16_t>(x + 10);
        const size_t needed = gstex::image_bytes(format, w, height);
        auto *data = at(x, 0, needed);
        if (!needed || !data)
            return 0;
        if (transfers)
            new (transfers + i) Tex1Xfer{data, scalar<uint16_t>(x + 4), x[6], x[7], w, height};
    }
    if (const auto p = scalar<uint32_t>(h + 0x20)) {
        const auto *head = field(p, 4);
        if (!head || (p & 3))
            return 0;
        const auto count = scalar<uint32_t>(head);
        if (count > (length - base - p - 4) / 4 || !a.reserve(variations, size_t(count) + 1))
            return 0;
        if (variations)
            new (variations) uintptr_t(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto entry = scalar<uint32_t>(head + 4 + size_t(i) * 4);
            const auto *record = field(entry, 4);
            if (entry) {
                if (!record || (reinterpret_cast<uintptr_t>(record) & 3))
                    return 0;
                const auto n = scalar<uint16_t>(record);
                if (!field(entry, 4 + size_t(n) * 4))
                    return 0;
                for (unsigned j = 0; j < n; ++j)
                    if ((scalar<uint32_t>(record + 4 + j * 4) >> 23) >= nTex)
                        return 0;
            }
            if (variations)
                new (variations + 1 + i) uintptr_t(reinterpret_cast<uintptr_t>(record));
        }
    }
    if (const auto p = scalar<uint32_t>(h + 0x24)) {
        const auto *header = field(p, 8);
        if (!header || !a.reserve(anim, 1))
            return 0;
        const auto count = scalar<uint16_t>(header);
        const auto *channel = at(header, 4, size_t(count) * 0x20);
        ClutAnimChannel *channels;
        if ((count && !channel) || !a.reserve(channels, count))
            return 0;
        if (anim)
            new (anim) ClutAnimTable{count, scalar<uint16_t>(header + 2), count ? channels : nullptr};
        for (unsigned i = 0; i < count; ++i, channel += 0x20) {
            const auto nColors = scalar<uint16_t>(channel + 4);
            const auto nKeys = scalar<uint16_t>(channel + 6);
            const size_t paletteBytes = size_t(nColors) * 4;
            auto *dest = at(channel, 8, paletteBytes);
            const auto *key = at(channel, 0x0c, size_t(nKeys) * 8);
            ClutKey *keys;
            if (!nKeys || !nColors || !key || !dest || (reinterpret_cast<uintptr_t>(dest) & 3) ||
                !a.reserve(keys, nKeys))
                return 0;
            for (unsigned k = 0; k < nKeys; ++k, key += 8) {
                const auto time = scalar<float>(key);
                auto *pal = at(key, 4, paletteBytes);
                if (!std::isfinite(time) || (nKeys > 1 && time == 0) || !pal || (reinterpret_cast<uintptr_t>(pal) & 3))
                    return 0;
                if (keys)
                    new (keys + k) ClutKey{time, reinterpret_cast<u32 *>(pal)};
            }
            if (channels) {
                auto *it = new (channels + i) ClutAnimChannel{};
                it->id = scalar<uint16_t>(channel);
                it->mode = scalar<uint16_t>(channel + 2);
                it->nColors = nColors;
                it->nKeys = nKeys;
                it->dest = reinterpret_cast<u32 *>(dest);
                it->keys = keys;
                it->next = nKeys > 1;
                it->hold = keys[0].time < 0;
                it->dir = 1;
                it->lerp = 1;
            }
        }
    }
    if (img) {
        new (img) Tex1Image{kMagic, img, extra, scalar<uint32_t>(h + 0x0c), scalar<uint16_t>(h + 0x10),
                            scalar<uint16_t>(h + 0x12), nTex, nXfer, nTex ? regs : nullptr,
                            nXfer ? transfers : nullptr, variations, anim, {}};
        std::memcpy(img->unk_28, h + 0x28, 8);
        static_assert(sizeof(GsTexRegs) == 0x28);
        for (unsigned i = 0; i < nTex; ++i)
            new (regs + i) GsTexRegs(scalar<GsTexRegs>(t + i * 0x28));
    }
    return a.used;
}
} // namespace

size_t tex1_file_size(void *bytes, size_t length, size_t offset)
{
    Arena arena{nullptr, kMaxMetadataSize};
    return materialize(arena, static_cast<uint8_t *>(bytes), length, offset);
}

Tex1Image *tex1_file_build(void *storage, size_t capacity, void *bytes, size_t length, size_t offset)
{
    constexpr size_t alignment = alignof(Tex1Image) > alignof(GsTexRegs) ? alignof(Tex1Image) : alignof(GsTexRegs);
    if (!storage || (reinterpret_cast<uintptr_t>(storage) & (alignment - 1)))
        return nullptr;
    Arena arena{static_cast<uint8_t *>(storage), capacity};
    return materialize(arena, static_cast<uint8_t *>(bytes), length, offset) ? static_cast<Tex1Image *>(storage) : nullptr;
}
