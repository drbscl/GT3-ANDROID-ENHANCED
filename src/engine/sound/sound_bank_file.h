#pragma once

#include "engine/media/G002_mpeg_frameq.h"
#include "game/sound/T468_gtsound.h"

#include <climits>
#include <cstring>
#include <new>

#if UINTPTR_MAX > UINT32_MAX
namespace sound_bank_file {

struct DiskHeader {
    u32 magic, self, size, spuBase, spuSize, samples;
    u32 records[4];  // INST: count/pointer for zones and programs; ENGN: both segment sets.
};
static_assert(sizeof(DiskHeader) == 0x28);
static_assert(sizeof(InstBank) >= sizeof(EngnBank));
static_assert(sizeof(InstZone) == sizeof(SoundProgram));

inline size_t table_offset(const DiskHeader &h)
{
    constexpr size_t alignment = alignof(InstProgram *);
    return (sizeof(InstBank) + h.samples - sizeof(DiskHeader) + alignment - 1) & ~(alignment - 1);
}

inline int native_size(const DiskHeader &h, u32 stored)
{
    if ((h.magic != INST_MAGIC && h.magic != ENGN_MAGIC) || h.size < sizeof(DiskHeader) ||
        h.size > h.samples || h.samples > stored || h.spuSize > stored - h.samples)
        return 0;
    const size_t bytes = table_offset(h) + (h.magic == INST_MAGIC ? size_t(h.records[2]) * sizeof(InstProgram *) : 0);
    return bytes <= INT_MAX ? static_cast<int>(bytes) : 0;
}

inline u8 *payload(void *native)
{
    return static_cast<u8 *>(native) + sizeof(InstBank);
}

// Payloads with no host pointers are read directly behind the native header.
// Only the INST program pointer table needs a second, widened representation.
inline bool decode(void *native, const DiskHeader &h, int size, u32 spuBase)
{
    auto resolve = [&](u32 ptr, u32 count, size_t stride) -> u8 * {
        if (!ptr || ptr < h.self)
            return nullptr;
        const u32 off = ptr - h.self;
        if (off < sizeof(DiskHeader) || (off & 3u) || off > h.samples || count > (h.samples - off) / stride)
            return nullptr;
        return payload(native) + off - sizeof(DiskHeader);
    };
    const u32 spuDelta = spuBase ? spuBase - h.spuBase : 0;
    if (h.magic == INST_MAGIC) {
        auto *zones = reinterpret_cast<InstZone *>(resolve(h.records[1], h.records[0], sizeof(InstZone)));
        const auto *programs = resolve(h.records[3], h.records[2], sizeof(u32));
        if ((h.records[0] && !zones) || (h.records[2] && !programs))
            return false;
        auto **table = reinterpret_cast<InstProgram **>(static_cast<u8 *>(native) + table_offset(h));
        for (u32 i = 0; i < h.records[2]; ++i) {
            u32 pointer;
            std::memcpy(&pointer, programs + i * sizeof(pointer), sizeof(pointer));
            auto *program = resolve(pointer, 1, offsetof(InstProgram, zone));
            if (!program || !resolve(pointer, 1, offsetof(InstProgram, zone) + program[0]))
                return false;
            table[i] = reinterpret_cast<InstProgram *>(program);
        }
        auto *bank = new (native) InstBank{h.magic, native, size, spuBase ? spuBase : h.spuBase,
                                           static_cast<int>(h.spuSize), nullptr, h.records[0], zones,
                                           h.records[2], h.records[2] ? table : nullptr};
        for (u32 i = 0; i < bank->nzones; ++i)
            zones[i].addr += spuDelta >> 3;
    } else {
        auto *bank = new (native) EngnBank{h.magic, native, size, spuBase ? spuBase : h.spuBase,
                                           static_cast<int>(h.spuSize), nullptr, {}};
        for (unsigned i = 0; i < 2; ++i) {
            const u32 count = h.records[i * 2];
            auto *segments = reinterpret_cast<EngnSeg *>(resolve(h.records[i * 2 + 1], count, sizeof(EngnSeg)));
            if (count && !segments)
                return false;
            bank->set[i] = {count, segments};
            for (u32 j = 0; j < count; ++j) {
                if (i == 0 || !bank->set[0].count || &segments[j] < bank->set[0].segs ||
                    &segments[j] >= bank->set[0].segs + bank->set[0].count)
                    segments[j].addr += spuDelta;
            }
        }
    }
    return true;
}

inline void rebase(SoundBankHeader *destination, const SoundBankHeader *source)
{
    if (destination == source)
        return;
    auto move = [&](auto *ptr) -> decltype(ptr) {
        return ptr ? reinterpret_cast<decltype(ptr)>(reinterpret_cast<u8 *>(destination) +
                     (reinterpret_cast<const u8 *>(ptr) - reinterpret_cast<const u8 *>(source))) : nullptr;
    };
    destination->self = destination;
    if (source->magic == INST_MAGIC) {
        auto *bank = reinterpret_cast<InstBank *>(destination);
        const auto *old = reinterpret_cast<const InstBank *>(source);
        bank->zones = move(old->zones);
        bank->programs = move(old->programs);
        for (u32 i = 0; i < bank->nprograms; ++i)
            bank->programs[i] = move(old->programs[i]);
    } else if (source->magic == ENGN_MAGIC) {
        auto *bank = reinterpret_cast<EngnBank *>(destination);
        const auto *old = reinterpret_cast<const EngnBank *>(source);
        for (unsigned i = 0; i < 2; ++i)
            bank->set[i].segs = move(old->set[i].segs);
    }
}

} // namespace sound_bank_file
#endif
