#include <cstdint>

#if UINTPTR_MAX > UINT32_MAX
#include <new>
#include <type_traits>

#include "game/sound/sound_archive.h"
#include "game/sound/gtsound_internal.h"
#include "libc.h"
#include "platform/log.h"

namespace {
constexpr size_t kTrack = 0x14;
constexpr size_t kGroup = 8;
constexpr size_t kMarkers = 0x10c;

struct Archive {
    const u8 *bytes;
    size_t size;

    bool array(size_t offset, size_t count, size_t stride) const {
        return offset <= size && count <= (size - offset) / stride;
    }

    u32 word(size_t offset) const {
        const auto *p = bytes + offset;
        return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24);
    }

    const char *string(size_t offset) const {
        if (offset >= size || !memchr(bytes + offset, 0, size - offset))
            return nullptr;
        return reinterpret_cast<const char *>(bytes + offset);
    }
};

bool decode_markers(const Archive &a, u32 offset, BgmMarkers &out)
{
    if (!a.array(offset, 1, kMarkers))
        return false;
    const u32 base = a.word(offset);
    out.base = &out;
    const u32 rate = a.word(size_t(offset) + 4);
    if (!rate || rate > INT32_MAX)
        return false;
    out.rate = int(rate);
    out.length = a.word(size_t(offset) + 8);
    for (unsigned channel = 0; channel < 32; ++channel) {
        const u32 count = a.word(size_t(offset) + 0x0c + channel * 4);
        out.count[channel] = 0;
        out.times[channel] = nullptr;
        if (!count)
            continue;
        const size_t times = size_t(offset) + (a.word(size_t(offset) + 0x8c + channel * 4) - base);
        if (count > INT32_MAX || times < size_t(offset) + kMarkers || (times & 3) || !a.array(times, count, 4))
            return false;
        out.count[channel] = int(count);
        out.times[channel] = reinterpret_cast<u32 *>(const_cast<u8 *>(a.bytes + times));
    }
    return true;
}

template <bool Ads> using Info = std::conditional_t<Ads, AdsInf, MusicInf>;

template <bool Ads> Info<Ads> *decode(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *))
{
    const Archive a{static_cast<const u8 *>(bytes), size};
    constexpr size_t header = Ads ? 0x10 : 0x14;
    constexpr u32 magic = Ads ? 0x5344414d : 0x5145534d; // MADS / MSEQ
    if (!bytes || size < header || a.word(0) != magic || a.word(4) != 1)
        return nullptr;
    const u32 ngroups = Ads ? u32(ADS_GROUP_COUNT) : a.word(0x0c);
    const u32 total = a.word(header - 4);
    const u32 base = a.word(8);
    if (!ngroups || !a.array(header, ngroups, kGroup))
        return nullptr;
    const u32 first = a.word(header) - base;
    if (first < header + size_t(ngroups) * kGroup || !a.array(first, total, kTrack))
        return nullptr;

    // These native records all have pointer alignment and share one block.
    static_assert(alignof(Info<Ads>) == alignof(BgmTrackList) && alignof(BgmTrackList) == alignof(BgmTrack) &&
                  alignof(BgmTrack) == alignof(BgmMarkers));
    const size_t groupBytes = Ads ? 0 : sizeof(BgmTrackList) * ngroups;
    const size_t trackBytes = sizeof(BgmTrack) * total;
    const size_t markerBytes = Ads ? sizeof(BgmMarkers) * total : 0;
    auto *mem = static_cast<u8 *>(alloc(sizeof(Info<Ads>) + groupBytes + trackBytes + markerBytes));
    if (!mem)
        return nullptr;
    auto *inf = new (mem) Info<Ads>;
    memcpy(inf->unk_00, a.bytes, 8);
    inf->archive = bytes;
    inf->total = total;
    auto *tables = mem + sizeof(Info<Ads>);
    if constexpr (!Ads) {
        inf->ngroups = ngroups;
        inf->group = reinterpret_cast<BgmTrackList *>(tables);
    }
    auto *tracks = reinterpret_cast<BgmTrack *>(tables + groupBytes);
    auto *markers = reinterpret_cast<BgmMarkers *>(tables + groupBytes + trackBytes);
    const auto invalid = [&]() -> Info<Ads> * { release(mem); return nullptr; };
    for (u32 i = 0; i < ngroups; ++i) {
        const size_t group = header + size_t(i) * kGroup;
        const u32 diskTracks = a.word(group) - base;
        const u32 count = a.word(group + 4);
        if (diskTracks < first || (diskTracks - first) % kTrack)
            return invalid();
        const size_t start = (diskTracks - first) / kTrack;
        if (start > total || count > total - start)
            return invalid();
        new (inf->group + i) BgmTrackList(tracks + start, count);
    }
    for (u32 i = 0; i < total; ++i) {
        const size_t off = first + size_t(i) * kTrack;
        auto &out = *new (tracks + i) BgmTrack;
        out.group = a.string(a.word(off) - base);
        out.name = a.string(a.word(off + 4) - base);
        out.title = a.string(a.word(off + 8) - base);
        out.artist = a.string(a.word(off + 12) - base);
        if (!out.group || !out.name || !out.title || !out.artist)
            return invalid();
        if constexpr (Ads) {
            out.markers = new (markers + i) BgmMarkers;
            if (!decode_markers(a, a.word(off + 16) - base, *out.markers))
                return invalid();
        } else {
            out.seq = static_cast<int>(a.word(off + 16));
        }
    }
    return inf;
}

template <class Decode> auto load(const char *path, Decode decode_file)
{
    const int size = file_read_payload_size(path, 1);
    void *bytes = size > 0 ? file_read_blocking(path, nullptr, 0, 1, &vol_device_object) : nullptr;
    auto *inf = decode_file(bytes, size > 0 ? size : 0, [](size_t n) { return malloc(n); }, [](void *p) { free(p); });
    if (!inf) {
        free(bytes);
        pclog::fatal("Could not load required sound archive '%s'", path);
    }
    return inf;
}
} // namespace

AdsInf *bgm_decode_ads(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *))
{
    return decode<true>(bytes, size, alloc, release);
}

MusicInf *bgm_decode_music(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *))
{
    return decode<false>(bytes, size, alloc, release);
}

SeInf *sound_decode_effects(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *))
{
    const Archive a{static_cast<const u8 *>(bytes), size};
    constexpr size_t header = 0x10;
    constexpr size_t stride = 8;
    if (!bytes || size < header || a.word(0) != 0x45535447 /* GTSE */ || a.word(4) != 1)
        return nullptr;
    const auto count = a.word(12);
    const auto base = a.word(8);
    if (!count || !a.array(header, count, stride))
        return nullptr;
    auto *mem = static_cast<u8 *>(alloc(sizeof(SeInf) + sizeof(SeInfEntry) * count));
    if (!mem)
        return nullptr;
    auto *inf = new (mem) SeInf;
    memcpy(inf->unk_00, bytes, 8);
    inf->archive = bytes;
    inf->count = count;
    inf->entry = reinterpret_cast<SeInfEntry *>(mem + sizeof(SeInf));
    for (u32 i = 0; i < count; ++i) {
        const size_t offset = header + size_t(i) * stride;
        const auto *name = a.string(a.word(offset) - base);
        const auto code = a.word(offset + 4);
        if (!name || SE_CODE_BANK(code) >= SE_BANK_COUNT) {
            release(mem);
            return nullptr;
        }
        new (inf->entry + i) SeInfEntry{name, code};
    }
    return inf;
}

SeqgArchive *sound_decode_sequences(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *))
{
    const Archive a{static_cast<const u8 *>(bytes), size};
    constexpr size_t header = 0x0c;
    constexpr size_t stride = 8 + 4 * SEQ_NUM_TRACKS;
    if (!bytes || size < header || a.word(0) != SEQG_MAGIC)
        return nullptr;
    const u32 base = a.word(4);
    const u32 count = a.word(8);
    if (!count || !a.array(header, count, stride))
        return nullptr;

    static_assert(alignof(SeqgArchive) >= alignof(SeqgEntry));
    auto *mem = static_cast<u8 *>(alloc(sizeof(SeqgArchive) + sizeof(SeqgEntry) * count));
    if (!mem)
        return nullptr;
    auto *bank = new (mem) SeqgArchive{bytes, count, reinterpret_cast<SeqgEntry *>(mem + sizeof(SeqgArchive))};
    const size_t tracksBegin = header + stride * count;
    for (u32 i = 0; i < count; ++i) {
        const size_t off = header + stride * i;
        const u32 fields = a.word(off);
        auto &entry = *new (bank->entries + i) SeqgEntry;
        entry.volume = u16(fields);
        entry.unk_02 = u16(fields >> 16);
        entry.tempo = static_cast<s32>(a.word(off + 4));
        if (entry.tempo <= 0) {
            release(mem);
            return nullptr;
        }
        for (int k = 0; k < SEQ_NUM_TRACKS; ++k) {
            const u32 address = a.word(off + 8 + 4 * k);
            entry.tracks[k] = nullptr;
            if (address != 0) {
                const u32 trackOffset = address - base;
                if (trackOffset < tracksBegin || trackOffset >= size) {
                    release(mem);
                    return nullptr;
                }
                entry.tracks[k] = static_cast<u8 *>(bytes) + trackOffset;
            }
        }
    }
    return bank;
}

AdsInf *bgm_load_ads_archive(const char *path) { return load(path, bgm_decode_ads); }
MusicInf *bgm_load_music_archive(const char *path) { return load(path, bgm_decode_music); }
SeInf *sound_load_effects_archive(const char *path) { return load(path, sound_decode_effects); }
SeqgArchive *sound_load_sequence_archive(const char *path) { return load(path, sound_decode_sequences); }
#endif
