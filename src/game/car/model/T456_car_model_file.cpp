/* T456_car_model_file.cpp - CarModelFile, a loaded car model file: the
 * description (T455), the body (a ModelSet, T451), the tyre and wheel
 * files (T447) (unit u102). */
#include "engine/gfx/model_set_internal.h"
#include "game/car/model/T456_car_model_file.h"
#include "engine/pgl/native/pgl_bridge.h"
#include "engine/pgl/tex1_file.h"
#include "libc.h"

#include <new>

namespace {

struct DiskCar {
    u32 base, info, body, tire, wheel, extra;
};

struct DiskTire {
    char magic[4];
    u32 base;
    u8 unknown[8];
    u32 texHeight;
    s32 flags;
    f32 power;
    u32 tex;
};

struct DiskWheel {
    char magic[4];
    u32 base;
    u8 unknown08[4];
    s32 size, flags;
    u8 unknown14[8];
    u32 model;
};

static_assert(sizeof(DiskCar) == 0x18 && sizeof(DiskTire) == 0x20 && sizeof(DiskWheel) == 0x20);

template <class T>
bool read_header(const void *raw, size_t size, size_t offset, T &out)
{
    if (!raw || offset > size || sizeof(T) > size - offset)
        return false;
    memcpy(&out, static_cast<const u8 *>(raw) + offset, sizeof(T));
    return true;
}

bool read_wheel(const void *raw, size_t size, size_t offset, DiskWheel &wheel)
{
    return read_header(raw, size, offset, wheel) && memcmp(wheel.magic, "GTTW", 4) == 0 &&
           wheel.size >= int(sizeof(DiskWheel)) && size_t(wheel.size) <= size - offset;
}

#if UINTPTR_MAX > UINT32_MAX

// Native metadata shares one allocation per car (or standalone tyre/wheel).
// The existing asset readers keep their large payloads in the file buffer.
struct Layout {
    size_t size;
    bool reserve(size_t bytes, size_t alignment, size_t &at)
    {
        const size_t pad = (-size) & (alignment - 1);
        if (pad > SIZE_MAX - size || bytes > SIZE_MAX - size - pad)
            return false;
        at = size + pad;
        size = at + bytes;
        return true;
    }
    template <class T> bool reserve(size_t &at) { return reserve(sizeof(T), alignof(T), at); }
};

struct TirePart {
    DiskTire disk;
    size_t texOffset, texAt, texBytes;

    bool plan(void *raw, size_t size, size_t at, Layout &layout)
    {
        if (!read_header(raw, size, at, disk) || memcmp(disk.magic, "GTTR", 4) != 0 ||
            disk.tex < disk.base || disk.tex - disk.base < sizeof(DiskTire) ||
            disk.tex - disk.base >= size - at)
            return false;
        texOffset = at + (disk.tex - disk.base);
        texBytes = tex1_file_size(raw, size, texOffset);
        return texBytes && layout.reserve(texBytes, kModelSetFileAlignment, texAt);
    }

    TireFile2 *build(u8 *meta, size_t at, void *raw, size_t size) const
    {
        auto *tex = tex1_file_build(meta + texAt, texBytes, raw, size, texOffset);
        if (!tex || !tex->nTex)
            return nullptr;
        auto *tire = new (meta + at) TireFile2{};
        memcpy(tire->unk_00, disk.magic, sizeof(disk.magic));
        memcpy(tire->unk_08, disk.unknown, sizeof(disk.unknown));
        tire->base = tire;
        tire->texHeight = disk.texHeight;
        tire->flags = disk.flags;
        tire->power = disk.power;
        tire->tex = tex;
        return tire;
    }
};

struct WheelPart {
    DiskWheel disk;
    size_t offset, modelAt, modelBytes;

    bool plan(void *raw, size_t size, size_t at, Layout &layout)
    {
        offset = at;
        if (!read_wheel(raw, size, at, disk) || disk.model < disk.base ||
            disk.model - disk.base < sizeof(DiskWheel) || disk.model - disk.base >= u32(disk.size))
            return false;
        modelBytes = modelset_file_size(static_cast<u8 *>(raw) + at, disk.size, disk.model - disk.base);
        return modelBytes && layout.reserve(modelBytes, kModelSetFileAlignment, modelAt);
    }

    WheelFile2 *build(u8 *meta, size_t at, void *raw) const
    {
        auto *model = modelset_file_build(meta + modelAt, modelBytes, static_cast<u8 *>(raw) + offset,
                                          disk.size, disk.model - disk.base);
        if (!model)
            return nullptr;
        auto *wheel = new (meta + at) WheelFile2{};
        memcpy(wheel->unk_00, disk.magic, sizeof(disk.magic));
        memcpy(wheel->unk_08, disk.unknown08, sizeof(disk.unknown08));
        memcpy(wheel->unk_14, disk.unknown14, sizeof(disk.unknown14));
        wheel->base = wheel;
        wheel->size = disk.size;
        wheel->flags = disk.flags;
        wheel->model = model;
        return wheel;
    }
};

struct CarMeta {
    CarModelFile file;
    CarModelInfo info;
};

void register_model(ModelSet *set)
{
    if (!set || !set->packets)
        return;
    for (int i = 0; i < set->nPackets; ++i)
        if (set->packets[i])
            pglr_model_loaded(set->packets[i]);
    pglr_modelset_loaded(reinterpret_cast<const void *const *>(set->packets), set->nPackets);
}

void release_model_textures(ModelSet *set)
{
    if (!set)
        return;
    const auto clear = [set](Tex1Image **table) {
        if (table)
            for (int i = 0; i < set->nTex; ++i)
                if (table[i])
                    tex1_overflow(table[i], 0);
    };
    clear(set->tex);
    for (int i = 0; set->texSets && i < set->nTexSets; ++i)
        if (set->texSets[i] != set->tex)
            clear(set->texSets[i]);
}

#else

/* (no test of a zero delta here.)  Each part is relocated in a statement
 * block (`do { } while (0)', ? a macro, as T447's tire_file_relocate /
 * wheel_file_relocate): its loop notes keep the base store ahead of the
 * first load, as retail. */
// FUNC 0x002272B0 carmodelfile_relocate
void carmodelfile_relocate(CarModelFile *f)
{
    int delta = (u8 *)f - (u8 *)f->base;

    f->base = f;
    do {
        if (f->info != NULL) {
            U102_RELOC(f->info, delta);
            carmodelinfo_relocate(f->info);
        }
    } while (0);
    do {
        if (f->body != NULL) {
            U102_RELOC(f->body, delta);
            modelset_relocate(f->body);
        }
    } while (0);
    do {
        if (f->tire != NULL) {
            U102_RELOC(f->tire, delta);
            tire_file_relocate(f->tire);
        }
    } while (0);
    do {
        if (f->wheel != NULL) {
            U102_RELOC(f->wheel, delta);
            wheel_file_relocate(f->wheel);
        }
    } while (0);
    do {
        if (f->unk_14 != NULL)
            U102_RELOC(f->unk_14, delta);
    } while (0);
}
#endif

} // namespace

const void *carmodelfile_wheel_part(const void *raw, size_t size, u32 *wheelSize)
{
    DiskCar disk;
    DiskWheel wheel;
    if (!read_header(raw, size, 0, disk) || disk.wheel < disk.base ||
        disk.wheel - disk.base < sizeof(DiskCar) ||
        !read_wheel(raw, size, disk.wheel - disk.base, wheel))
        return nullptr;
    *wheelSize = wheel.size;
    return static_cast<const u8 *>(raw) + (disk.wheel - disk.base);
}

CarModelFile *carmodelfile_decode(void *raw, size_t size)
{
    DiskCar disk;
    if (!read_header(raw, size, 0, disk))
        return nullptr;
#if UINTPTR_MAX > UINT32_MAX
    const auto valid = [&](u32 address) {
        return !address || (address >= disk.base && address - disk.base >= sizeof(DiskCar) &&
                            address - disk.base < size);
    };
    if (!valid(disk.info) || !disk.info || !valid(disk.body) || !valid(disk.tire) ||
        !valid(disk.wheel) || !valid(disk.extra))
        return nullptr;
    auto *bytes = static_cast<u8 *>(raw);
    const size_t infoOffset = disk.info - disk.base;
    if (size - infoOffset < 4 || memcmp(bytes + infoOffset, "GTCI", 4) != 0)
        return nullptr;

    Layout layout{sizeof(CarMeta)};
    size_t bodyAt = 0, tireAt = 0, wheelAt = 0, bodyBytes = 0;
    if (disk.body) {
        bodyBytes = modelset_file_size(raw, size, disk.body - disk.base);
        if (!bodyBytes || !layout.reserve(bodyBytes, kModelSetFileAlignment, bodyAt))
            return nullptr;
    }
    TirePart tire;
    WheelPart wheel;
    if ((disk.tire && (!layout.reserve<TireFile2>(tireAt) || !tire.plan(raw, size, disk.tire - disk.base, layout))) ||
        (disk.wheel && (!layout.reserve<WheelFile2>(wheelAt) || !wheel.plan(raw, size, disk.wheel - disk.base, layout))))
        return nullptr;

    auto *meta = static_cast<u8 *>(memalign(kModelSetFileAlignment, layout.size));
    if (!meta)
        return nullptr;
    auto *root = new (meta) CarMeta{};
    if (!carmodelinfo_decode(raw, size, infoOffset, root->info)) {
        free(meta);
        return nullptr;
    }
    auto *file = &root->file;
    file->base = file;
    file->info = &root->info;
    if (disk.body)
        file->body = modelset_file_build(meta + bodyAt, bodyBytes, raw, size, disk.body - disk.base);
    if (disk.tire)
        file->tire = tire.build(meta, tireAt, raw, size);
    if (disk.wheel)
        file->wheel = wheel.build(meta, wheelAt, raw);
    if ((disk.body && !file->body) || (disk.tire && !file->tire) || (disk.wheel && !file->wheel)) {
        free(meta);
        return nullptr;
    }
    file->unk_14 = disk.extra ? bytes + (disk.extra - disk.base) : nullptr;
    file->workArea = reinterpret_cast<void *>((uintptr_t(bytes + size) + 63) & ~uintptr_t(63));
    register_model(file->body);
    if (file->wheel)
        register_model(file->wheel->model);
    return file;
#else
    auto *file = static_cast<CarModelFile *>(raw);
    carmodelfile_relocate(file);
    return file;
#endif
}

void carmodelfile_release(CarModelFile *file)
{
#if UINTPTR_MAX > UINT32_MAX
    if (file) {
        release_model_textures(file->body);
        if (file->wheel)
            release_model_textures(file->wheel->model);
        if (file->tire)
            tex1_overflow(file->tire->tex, 0);
    }
    free(file);
#else
    (void)file; // The view is in the caller's file buffer.
#endif
}

TireFile2 *tire_file_decode(void *raw, size_t size)
{
#if UINTPTR_MAX > UINT32_MAX
    Layout layout{sizeof(TireFile2)};
    TirePart part;
    if (!part.plan(raw, size, 0, layout))
        return nullptr;
    auto *meta = static_cast<u8 *>(memalign(kModelSetFileAlignment, layout.size));
    if (!meta)
        return nullptr;
    auto *tire = part.build(meta, 0, raw, size);
    if (!tire)
        free(meta);
    return tire;
#else
    DiskTire disk;
    if (!read_header(raw, size, 0, disk) || memcmp(disk.magic, "GTTR", 4) != 0 || !disk.tex)
        return nullptr;
    auto *tire = static_cast<TireFile2 *>(raw);
    tire_file_relocate(tire);
    return tire;
#endif
}

void tire_file_release(TireFile2 *tire)
{
#if UINTPTR_MAX > UINT32_MAX
    if (tire)
        tex1_overflow(tire->tex, 0);
    free(tire);
#else
    (void)tire;
#endif
}

WheelFile2 *wheel_file_decode(void *raw, size_t size)
{
#if UINTPTR_MAX > UINT32_MAX
    Layout layout{sizeof(WheelFile2)};
    WheelPart part;
    if (!part.plan(raw, size, 0, layout))
        return nullptr;
    auto *meta = static_cast<u8 *>(memalign(kModelSetFileAlignment, layout.size));
    if (!meta)
        return nullptr;
    auto *wheel = part.build(meta, 0, raw);
    if (!wheel)
        free(meta);
    else
        register_model(wheel->model);
    return wheel;
#else
    DiskWheel disk;
    if (!read_wheel(raw, size, 0, disk) || !disk.model)
        return nullptr;
    auto *wheel = static_cast<WheelFile2 *>(raw);
    wheel_file_relocate(wheel);
    return wheel;
#endif
}

void wheel_file_release(WheelFile2 *wheel)
{
#if UINTPTR_MAX > UINT32_MAX
    if (wheel)
        release_model_textures(wheel->model);
    free(wheel);
#else
    (void)wheel;
#endif
}

/* The packet scratch space after the original file, aligned to 64 bytes. */
// FUNC 0x00227358 carmodelfile_work_area
void *carmodelfile_work_area(CarModelFile *f)
{
#if UINTPTR_MAX > UINT32_MAX
    return f->workArea;
#else
    return reinterpret_cast<void *>((uintptr_t(f->wheel) + f->wheel->size + 63) & ~uintptr_t(63));
#endif
}
