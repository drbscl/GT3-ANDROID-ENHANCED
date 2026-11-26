#include "engine/gfx/model_set_internal.h"
#include "engine/pgl/tex1_file.h"
#include "engine/pgl/vif_model_file.h"

#include <cstddef>
#include <cstring>
#include <new>

namespace {

struct ModelHeader {
    u32 magic, base;
    u8 unk08[8];
    u16 nParts, nPackets, nMaterials, nTex, nTexSets, nMaterialSets;
    u8 unk1c[4];
    u32 parts, packets, materials, tex, bounds, texSets, materialSets, anim;
};
static_assert(sizeof(ModelHeader) == 0x40);
constexpr size_t kMaterialRecord = 0x50;
constexpr size_t kTextureAlign = alignof(Tex1Image) > alignof(GsTexRegs) ? alignof(Tex1Image) : alignof(GsTexRegs);
static_assert(kModelSetFileAlignment >= alignof(GsMaterial) && kModelSetFileAlignment >= kTextureAlign);

struct Arena {
    u8 *out;
    size_t capacity, used = 0;
    u8 *take(size_t count, size_t stride, size_t alignment) {
        const size_t pad = (-used) & (alignment - 1);
        if (pad > capacity - used || count > (capacity - used - pad) / stride)
            return nullptr;
        used += pad;
        // In a sizing pass only the range is needed, not an object address.
        u8 *data = out ? out + used : reinterpret_cast<u8 *>(this);
        used += count * stride;
        return data;
    }
    template<class T> T *take(size_t count = 1) {
        return reinterpret_cast<T *>(take(count, sizeof(T), alignof(T)));
    }
};

struct File {
    u8 *data;
    size_t bytes, offset;
    u32 base;
    u8 *range(u32 address, size_t count = 1, size_t stride = 1) const {
        const int64_t at = int64_t(offset) + address - base;
        if (at < 0 || uint64_t(at) > bytes || count > (bytes - size_t(at)) / stride)
            return nullptr;
        return data + at;
    }
};

u32 word(const u8 *p) { u32 w; std::memcpy(&w, p, 4); return w; }

bool material_table(Arena &arena, const File &file, u32 address, size_t count, bool relocate, ModelMaterial *&table)
{
    table = nullptr;
    if (!address)
        return true;
    const u8 *disk = file.range(address, count, kMaterialRecord);
    table = arena.take<ModelMaterial>(count);
    if (!disk || !table)
        return false;
    for (size_t i = 0; i < count; ++i, disk += kMaterialRecord) {
        const u32 extra = word(disk + 0x48);
        auto *ptr = relocate && extra ? file.range(extra) : nullptr;
        if (arena.out) {
            auto *mat = new (table + i) ModelMaterial{};
            std::memcpy(&mat->ambient, disk + 0x00, sizeof(GsVec4));
            std::memcpy(&mat->diffuse, disk + 0x10, sizeof(GsVec4));
            std::memcpy(&mat->specular, disk + 0x20, sizeof(GsVec4));
            std::memcpy(&mat->emission, disk + 0x30, sizeof(GsVec4));
            std::memcpy(&mat->shininess, disk + 0x40, sizeof(float));
            mat->x44.flags = disk[0x44];
            // Some embedded GTM1 models use a context material here, with
            // a float scale in place of a saved address. Preserve that word.
            if (ptr)
                mat->x48.offset = ptr;
            else
                std::memcpy(&mat->x48.powTableScale, &extra, sizeof(extra));
            mat->shininessEnc = word(disk + 0x4c);
        }
    }
    return true;
}

bool texture_table(Arena &arena, const File &file, u32 address, size_t count, Tex1Image **&table)
{
    table = nullptr;
    if (!address)
        return true;
    const u8 *disk = file.range(address, count, 4);
    table = arena.take<Tex1Image *>(count);
    if (!disk || !table)
        return false;
    for (size_t i = 0; i < count; ++i) {
        const u32 entry = word(disk + i * 4);
        Tex1Image *tex = nullptr;
        if (entry) {
            auto *src = file.range(entry);
            if (!src)
                return false;
            const size_t offset = src - file.data;
            const size_t size = tex1_file_size(file.data, file.bytes, offset);
            auto *buf = size ? arena.take(size, 1, kTextureAlign) : nullptr;
            if (!buf || (arena.out && !(tex = tex1_file_build(buf, size, file.data, file.bytes, offset))))
                return false;
        }
        if (arena.out)
            new (table + i) Tex1Image *(tex);
    }
    return true;
}

template<class Entry, class ParseTable>
bool set_tables(Arena &arena, const File &file, u32 address, size_t count, u32 baseAddress,
                Entry *base, Entry **&sets, ParseTable parse)
{
    sets = nullptr;
    if (!address)
        return true;
    const u8 *disk = file.range(address, count, 4);
    sets = arena.take<Entry *>(count);
    if (!disk || !sets)
        return false;
    for (size_t i = 0; i < count; ++i) {
        const u32 entry = word(disk + i * 4);
        Entry *table = nullptr;
        if (entry == baseAddress)
            table = base;
        else {
            size_t first = 0;
            while (first < i && word(disk + first * 4) != entry)
                ++first;
            if (first < i) {
                if (arena.out)
                    table = sets[first];
            } else if (!parse(entry, table)) {
                return false;
            }
        }
        if (arena.out)
            new (sets + i) Entry *(table);
    }
    return true;
}

bool animations(Arena &arena, const File &file, u32 address, AnimSet *&anim)
{
    anim = nullptr;
    if (!address)
        return true;
    const u8 *disk = file.range(address, 4);
    if (!disk)
        return false;
    const u32 count = word(disk);
    if (count >= UINT32_MAX / 4 || !file.range(address, size_t(count) + 1, 4))
        return false;
    anim = arena.take<AnimSet>();
    if (!anim || (count > 1 && !arena.take<AnimTrack *>(count - 1)))
        return false;
    if (arena.out)
        new (anim) AnimSet{count, {}};
    for (size_t i = 0; i < count; ++i) {
        const u32 entry = word(disk + 4 + i * 4);
        const u8 *track = entry ? file.range(entry, sizeof(AnimTrack)) : nullptr;
        if (!track)
            return false;
        AnimTrack head;
        std::memcpy(&head, track, sizeof(head));
        if (head.type < ANIM_ANGLE_1 || head.type > ANIM_CYCLE)
            return false;
        const bool integer = head.type == ANIM_FRAME || head.type == ANIM_BLEND;
        const size_t prefix = integer ? 0x14 : 0x10;
        const size_t targetSize = head.type == ANIM_FRAME ? 2 : head.type == ANIM_BLEND ? 7 : 4;
        if (!file.range(entry, prefix + size_t(head.nTargets) * 4))
            return false;
        AnimTrack *native;
        u8 **targets = nullptr;
        if (integer) {
            auto *t = arena.take<AnimTrackI>();
            if (!t)
                return false;
            native = reinterpret_cast<AnimTrack *>(t);
            if (arena.out) {
                new (t) AnimTrackI{};
                std::memcpy(t, track, prefix);
                targets = t->targets;
            }
        } else {
            auto *t = arena.take<AnimTrackF>();
            if (!t)
                return false;
            native = reinterpret_cast<AnimTrack *>(t);
            if (arena.out) {
                new (t) AnimTrackF{};
                std::memcpy(t, track, prefix);
                targets = t->targets;
            }
        }
        if (head.nTargets > 1 && !arena.take<u8 *>(head.nTargets - 1))
            return false;
        for (size_t j = 0; j < head.nTargets; ++j) {
            auto *target = file.range(word(track + prefix + 4 * j), targetSize);
            if (!target)
                return false;
            if (arena.out)
                targets[j] = target;
        }
        if (arena.out)
            anim->tracks[i] = native;
    }
    return true;
}

size_t materialize(Arena &arena, u8 *data, size_t bytes, size_t offset)
{
    if (!data || offset > bytes || bytes - offset < sizeof(ModelHeader) || bytes > PTRDIFF_MAX)
        return 0;
    ModelHeader h;
    std::memcpy(&h, data + offset, sizeof(h));
    if (h.magic != 0x314d5447) // GTM1
        return 0;
    const File file{data, bytes, offset, h.base};
    ModelSet *model = arena.take<ModelSet>();
    if (!model)
        return 0;
    u8 **parts = nullptr;
    if (h.parts) {
        const auto *disk = file.range(h.parts, h.nParts, 4);
        parts = arena.take<u8 *>(h.nParts);
        if (!disk || !parts)
            return 0;
        for (size_t i = 0; i < h.nParts; ++i) {
            const u32 p = word(disk + 4 * i);
            auto *stream = p ? file.range(p) : nullptr;
            if (p && !stream)
                return 0;
            if (arena.out)
                new (parts + i) u8 *(stream);
        }
    }
    VifModel **packets = nullptr;
    if (h.packets) {
        const auto *disk = file.range(h.packets, h.nPackets, 4);
        packets = arena.take<VifModel *>(h.nPackets);
        if (!disk || !packets)
            return 0;
        for (size_t i = 0; i < h.nPackets; ++i) {
            const u32 p = word(disk + 4 * i);
            VifModel *packet = nullptr;
            if (p) {
                const auto *src = file.range(p);
                if (!src)
                    return 0;
                const size_t at = src - data;
                const size_t size = vif_model_file_size(data, bytes, at);
                auto *buf = size ? arena.take(size, 1, alignof(VifModel)) : nullptr;
                if (!buf || (arena.out && !(packet = vif_model_file_build(buf, size, data, bytes, at))))
                    return 0;
            }
            if (arena.out)
                new (packets + i) VifModel *(packet);
        }
    }
    auto *bounds = h.bounds ? file.range(h.bounds, h.nParts, sizeof(ModelSphere)) : nullptr;
    if (h.bounds && (!bounds || uintptr_t(bounds) % alignof(ModelSphere)))
        return 0;
    ModelMaterial *materials, **materialSets;
    Tex1Image **tex, ***texSets;
    AnimSet *anim;
    if (!material_table(arena, file, h.materials, h.nMaterials, true, materials) ||
        !texture_table(arena, file, h.tex, h.nTex, tex) ||
        !set_tables(arena, file, h.texSets, h.nTexSets, h.tex, tex, texSets,
                    [&](u32 addr, Tex1Image **&set) { return texture_table(arena, file, addr, h.nTex, set); }) ||
        !set_tables(arena, file, h.materialSets, h.nMaterialSets, h.materials, materials, materialSets,
                    [&](u32 addr, ModelMaterial *&set) { return material_table(arena, file, addr, h.nMaterials, false, set); }) ||
        !animations(arena, file, h.anim, anim))
        return 0;
    if (arena.out) {
        new (model) ModelSet{h.magic, model, {}, h.nParts, h.nPackets, h.nMaterials, h.nTex,
                             h.nTexSets, h.nMaterialSets, {}, parts, packets, materials, tex,
                             reinterpret_cast<ModelSphere *>(bounds), texSets, materialSets, anim};
        std::memcpy(model->unk_08, h.unk08, sizeof(h.unk08));
        std::memcpy(model->unk_1C, h.unk1c, sizeof(h.unk1c));
    }
    return arena.used;
}

} // namespace

size_t modelset_file_size(void *file, size_t bytes, size_t offset)
{
    Arena arena{nullptr, SIZE_MAX};
    return materialize(arena, static_cast<u8 *>(file), bytes, offset);
}

ModelSet *modelset_file_build(void *storage, size_t capacity, void *file, size_t bytes, size_t offset)
{
    if (!storage || uintptr_t(storage) % kModelSetFileAlignment)
        return nullptr;
    Arena arena{static_cast<u8 *>(storage), capacity};
    return materialize(arena, static_cast<u8 *>(file), bytes, offset) ? static_cast<ModelSet *>(storage) : nullptr;
}
