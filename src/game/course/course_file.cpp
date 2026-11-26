#include "game/course/course_file.h"

#if UINTPTR_MAX > UINT32_MAX
#include "libc.h"
#include "engine/gfx/T451_model_set.h"
#include "engine/gfx/T454_sprite_model.h"
#include "engine/pgl/G001_flare.h"
#include "engine/pgl/tex1_file.h"
#include "engine/pgl/vif_model_file.h"
#include "game/camera/T172_course_camera.h"
#include "game/car/physics/T167_rigid_body.h"
#include "game/course/T178_course_env.h"
#include "game/course/T179_course_data.h"
#include "game/course/T453_vision_list.h"
#include "game/course/T457_runway.h"
#include "game/effects/T159_flare.h"
#include "game/race/ai/T368_enemy_lines.h"
#include "game/race/display/race_display_draw_internal.h"
#include "game/race/display/race_meters_internal.h"
#include "game/race/dynamics/T361_drive_params.h"
#include "game/sound/T458_course_sound.h"

#include <new>

namespace {

// The EE files are little-endian, as are the supported native hosts. Load
// address words independently of alignment and of the runtime record layout.
template<class T = u32> T read(const u8 *p, size_t at = 0)
{
    T v;
    memcpy(&v, p + at, sizeof(v));
    return v;
}

template<size_t N> void copy(u8 (&out)[N], const u8 *src)
{
    memcpy(out, src, N);
}

struct File {
    u8 *data;
    size_t bytes;

    u8 *span(int64_t at, size_t count, size_t stride = 1) const
    {
        if (at < 0 || uint64_t(at) > bytes || count > (bytes - size_t(at)) / stride)
            return nullptr;
        return data + at;
    }

    size_t offset(const u8 *p) const { return p - data; }
};

struct Section {
    File file;
    u8 *start;
    u32 saved;

    u8 *ptr(u32 address, size_t count, size_t stride = 1) const
    {
        return address ? file.span(int64_t(file.offset(start)) + address - saved, count, stride) : nullptr;
    }

    template<class T> T *borrow(u32 address, size_t count = 1) const
    {
        auto *p = ptr(address, count, sizeof(T));
        return uintptr_t(p) % alignof(T) ? nullptr : reinterpret_cast<T *>(p);
    }
};

struct Arena {
    u8 *out;
    size_t capacity;
    // Remember the expensive nested sizes between passes. Extra sections
    // can spill past this scratch cache without changing the file limits.
    size_t (&embeddedSizes)[64];
    size_t nextEmbedded = 0;
    size_t used = 0;

    void *take(size_t bytes, size_t alignment)
    {
        const size_t pad = (-used) & (alignment - 1);
        if (pad > capacity - used || bytes > capacity - used - pad)
            return nullptr;
        used += pad;
        void *p = out ? out + used : static_cast<void *>(this);
        used += bytes;
        return p;
    }

    template<class T> T *take(size_t count = 1)
    {
        static_assert(alignof(T) <= kModelSetFileAlignment);
        if (count > SIZE_MAX / sizeof(T))
            return nullptr;
        return static_cast<T *>(take(count * sizeof(T), alignof(T)));
    }

    template<class T> T *tail(size_t extra, size_t stride)
    {
        static_assert(alignof(T) <= kModelSetFileAlignment);
        if (extra > (SIZE_MAX - sizeof(T)) / stride)
            return nullptr;
        return static_cast<T *>(take(sizeof(T) + extra * stride, alignof(T)));
    }

    template<class T, class Measure, class Build>
    T *embedded(File f, const u8 *p, size_t align, Measure measure, Build build)
    {
        const size_t at = f.offset(p), slot = nextEmbedded++;
        const bool cached = slot < sizeof(embeddedSizes) / sizeof(embeddedSizes[0]);
        const size_t bytes = out && cached ? embeddedSizes[slot] : measure(f.data, f.bytes, at);
        if (!out && cached)
            embeddedSizes[slot] = bytes;
        auto *storage = bytes ? static_cast<T *>(take(bytes, align)) : nullptr;
        return out && storage ? build(storage, bytes, f.data, f.bytes, at) : storage;
    }
};

bool tag(const u8 *p, const char (&magic)[5]) { return memcmp(p, magic, 4) == 0; }

ModelSet *model(File f, u8 *p, Arena &a)
{
    return a.embedded<ModelSet>(f, p, kModelSetFileAlignment, modelset_file_size, modelset_file_build);
}

VisionList *vision(File f, u8 *p, Arena &a)
{
    return a.embedded<VisionList>(f, p, alignof(VisionList), vision_file_size, vision_file_build);
}

Tex1Image *texture(File f, u8 *p, Arena &a)
{
    return a.embedded<Tex1Image>(f, p, kModelSetFileAlignment, tex1_file_size, tex1_file_build);
}

VifModel *packet(File f, u8 *p, Arena &a)
{
    return a.embedded<VifModel>(f, p, alignof(VifModel), vif_model_file_size, vif_model_file_build);
}

RunwayCellMap *cell_map(const Section &s, u32 address, Arena &a,
                        const u8 *sectors, u32 sectorCount, u32 wallCount, bool points)
{
    const auto *p = s.ptr(address, 8);
    if (!p)
        return nullptr;
    const s16 nx = read<s16>(p, 4), nz = read<s16>(p, 6);
    if (nx < 2 || nz < 2 || !s.ptr(address, 8 + size_t(nx + nz) * 4))
        return nullptr;
    const size_t count = size_t(nx - 1) * (nz - 1);
    const auto *diskCells = s.ptr(read(p), count, 4);
    auto *out = a.tail<RunwayCellMap>(size_t(nx + nz - 1), sizeof(f32));
    auto *cells = a.take<u16 *>(count);
    if (!diskCells || !out || !cells)
        return nullptr;
    if (!a.out)
        return out;

    new (out) RunwayCellMap{cells, nx, nz, {}};
    memcpy(out->bounds, p + 8, size_t(nx + nz) * 4);
    for (size_t i = 0; i < count; ++i) {
        auto *cell = s.borrow<u16>(read(diskCells, i * 4));
        if (!cell)
            return nullptr;
        cells[i] = cell;
        // The area walks dereference every cell, even empty ones (one zero).
        size_t at = s.file.offset(reinterpret_cast<u8 *>(cell));
        for (;;) {
            const u8 *entry = s.file.span(at, 2);
            if (!entry)
                return nullptr;
            const u16 n = read<u16>(entry);
            if (n == 0)
                break;
            if (!s.file.span(at, n + 2, 2))
                return nullptr;
            const u16 sector = read<u16>(entry, 2);
            if (sector >= sectorCount)
                return nullptr;
            const u32 limit = points ? wallCount : read<u16>(sectors, size_t(sector) * 0x40 + 2);
            for (size_t item = 0; item < n; ++item)
                if (read<u16>(entry, 4 + item * 2) >= limit)
                    return nullptr;
            at += size_t(n + 2) * 2;
        }
    }
    return out;
}

Runway *runway(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 0x60) || !tag(p, "GTRW"))
        return nullptr;
    static_assert(sizeof(RunwayGrid) == 0x10 && sizeof(RunwayMarker) == 8);
    static_assert(sizeof(RunwayLine) == 0x20 && sizeof(WallSeg) == 0x10);
    static_assert(sizeof(RunwayVertex) == 0x10 && sizeof(RunwayTri) == 0x10);
    static_assert(sizeof(GadgetDesc) == 0x20 && sizeof(RunwayLight) == 0x20);
    const Section s{f, p, read(p, 4)};
    const u16 markerCount = read<u16>(p, 0x22);
    const u32 gridCount = read(p, 0x28), sectorCount = read(p, 0x30), wallCount = read(p, 0x38);
    const int lineCount = read<s32>(p, 0x40), lightCount = read<s32>(p, 0x58);
    const u32 objectCount = read(p, 0x50);
    if (!gridCount || !sectorCount || lineCount < 0 || lightCount < 0)
        return nullptr;
    auto *markers = s.borrow<RunwayMarker>(read(p, 0x24), markerCount);
    auto *grid = s.borrow<RunwayGrid>(read(p, 0x2c), gridCount);
    auto *sectorDisk = s.ptr(read(p, 0x34), sectorCount, 0x40);
    auto *walls = s.borrow<WallSeg>(read(p, 0x3c), wallCount);
    auto *lines = s.borrow<RunwayLine>(read(p, 0x44), lineCount);
    auto *objects = s.borrow<GadgetDesc>(read(p, 0x54), objectCount);
    auto *lights = s.borrow<RunwayLight>(read(p, 0x5c), lightCount);
    if (!grid || !sectorDisk || (markerCount && !markers) || (wallCount && !walls) ||
        (lineCount && !lines) || (objectCount && !objects) || (lightCount && !lights))
        return nullptr;
    auto *out = a.take<Runway>();
    auto *sectors = a.take<RunwaySector>(sectorCount);
    if (!out || !sectors)
        return nullptr;
    if (a.out) {
        for (size_t i = 0; i < sectorCount; ++i) {
            const auto *d = sectorDisk + i * 0x40;
            const u16 nVerts = read<u16>(d), nTris = read<u16>(d, 2);
            const u16 nLines = read<u16>(d, 0x14), nNeighbours = read<u16>(d, 0x16);
            if (nNeighbours > 20)
                return nullptr;
            auto *verts = s.borrow<RunwayVertex>(read(d, 4), nVerts);
            auto *tris = s.borrow<RunwayTri>(read(d, 8), nTris);
            auto *sectorLines = s.borrow<u16>(read(d, 0x10), nLines);
            if ((nVerts && !verts) || (nTris && !tris) || (nLines && !sectorLines))
                return nullptr;
            for (size_t j = 0; j < nTris; ++j)
                for (u16 v : tris[j].v)
                    if (v >= nVerts)
                        return nullptr;
            for (size_t j = 0; j < nLines; ++j)
                if (sectorLines[j] >= lineCount)
                    return nullptr;
            for (size_t j = 0; j < nNeighbours; ++j)
                if (read<u16>(d, 0x18 + j * 2) >= sectorCount)
                    return nullptr;
            auto *r = new (sectors + i) RunwaySector{{}, verts, tris, {}, sectorLines, nLines, nNeighbours, {}};
            copy(r->unk_00, d);
            copy(r->unk_0C, d + 0xc);
            memcpy(r->neighbours, d + 0x18, sizeof(r->neighbours));
        }
    }
    const u32 triAddress = read(p, 0x48), pointAddress = read(p, 0x4c);
    auto *triMap = cell_map(s, triAddress, a, sectorDisk, sectorCount, wallCount, false);
    auto *pointMap = cell_map(s, pointAddress, a, sectorDisk, sectorCount, wallCount, true);
    if (!triMap || !pointMap)
        return nullptr;
    if (a.out) {
        new (out) Runway{{}, out, {}, read<f32>(p, 0x18), read<f32>(p, 0x1c), p[0x20], p[0x21],
                         markerCount, markers, {}, grid, sectorCount, sectors, {}, walls, lineCount,
                         lines, triMap, pointMap, objectCount, objects, lightCount, lights};
        copy(out->unk_00, p);
        copy(out->unk_08, p + 8);
        copy(out->unk_28, p + 0x28);
        copy(out->unk_38, p + 0x38);
    }
    return out;
}

bool camera_records(const Section &s, u32 address, int count, Arena &a, CourseCameraRecord *&out)
{
    out = nullptr;
    if (!count)
        return true;
    const auto *p = s.ptr(address, count, 0x80);
    out = a.take<CourseCameraRecord>(count);
    if (!p || !out)
        return false;
    if (!a.out)
        return true;
    for (int i = 0; i < count; ++i, p += 0x80) {
        auto *r = new (out + i) CourseCameraRecord{};
        static_assert(offsetof(CourseCameraRecord, table30) == 0x30);
        memcpy(r, p, 0x30); // Prefix contains no pointers.
        InterpTable **slots[] = {&r->table30, &r->zoom, &r->table38[0], &r->table38[1],
                                 &r->pos[0], &r->pos[1], &r->pos[2], &r->table4C[0], &r->table4C[1],
                                 &r->table4C[2], &r->target[0], &r->target[1], &r->target[2]};
        for (size_t j = 0; j < sizeof(slots) / sizeof(*slots); ++j) {
            const u32 saved = read(p, 0x30 + j * 4);
            if (!saved)
                continue;
            auto *table = s.borrow<InterpTable>(saved);
            if (!table || table->n < 1 || !s.ptr(saved, 4 + size_t(table->n) * sizeof(InterpPoint)))
                return false;
            *slots[j] = table;
        }
        r->fadeOutTime = read<f32>(p, 0x64);
        copy(r->unk_68, p + 0x68);
    }
    return true;
}

CourseCamera *cameras(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 0x3c) || !tag(p, "GTRC"))
        return nullptr;
    const Section s{f, p, read(p, 4)};
    const int count = read<s32>(p, 0x24), count2 = read<s32>(p, 0x2c);
    const u32 zoneCount = read(p, 0x34);
    if (count <= 0 || count2 < 0)
        return nullptr;
    static_assert(sizeof(CourseCameraZone) == 0x20 && sizeof(InterpPoint) == 8);
    auto *zones = s.borrow<CourseCameraZone>(read(p, 0x38), zoneCount);
    auto *out = a.take<CourseCamera>();
    CourseCameraRecord *records, *records2;
    if ((zoneCount && !zones) || !out ||
        !camera_records(s, read(p, 0x28), count, a, records) ||
        !camera_records(s, read(p, 0x30), count2, a, records2))
        return nullptr;
    if (a.out) {
        new (out) CourseCamera{{}, out, {}, read<f32>(p, 0x18), read<f32>(p, 0x1c), {},
                               count, records, count2, records2, zoneCount, zones};
        copy(out->unk_00, p);
        copy(out->unk_08, p + 8);
        copy(out->unk_20, p + 0x20);
    }
    return out;
}

FlareSourceData *flares(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 0x18) || !tag(p, "GTFX"))
        return nullptr;
    const Section s{f, p, read(p, 4)};
    const int present = read<s32>(p, 0x10);
    const u32 address = read(p, 0x14);
    auto *out = a.take<FlareSourceData>();
    FlareGroupTable *table = nullptr;
    if (!out)
        return nullptr;
    if (present && address) {
        const u8 *disk = s.ptr(address, 4);
        if (!disk)
            return nullptr;
        const u32 count = read(disk);
        if (!s.ptr(address, count + size_t(1), 4))
            return nullptr;
        table = a.tail<FlareGroupTable>(count ? count - 1 : 0, sizeof(FlareGroup *));
        if (!table)
            return nullptr;
        if (a.out) {
            new (table) FlareGroupTable{int(count), {}};
            static_assert(offsetof(FlareGroup, src) == 4 && sizeof(FlareSource) == 0x20);
            for (size_t i = 0; i < count; ++i) {
                const u32 saved = read(disk, 4 + i * 4);
                auto *group = s.borrow<FlareGroup>(saved, 0);
                if (saved) {
                    const u8 *head = s.ptr(saved, 4);
                    if (!group || !head || !s.ptr(saved, 4 + size_t(read(head)) * sizeof(FlareSource)))
                        return nullptr;
                }
                table->group[i] = group;
            }
        }
    }
    if (a.out) {
        new (out) FlareSourceData{{}, out, {}, present, table};
        copy(out->unk_00, p);
        copy(out->unk_08, p + 8);
    }
    return out;
}

CourseSound *sound(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 0x28) || !tag(p, "CRSS"))
        return nullptr;
    const Section s{f, p, read(p, 4)};
    auto *out = a.take<CourseSound>();
    if (!out)
        return nullptr;
    if (a.out) {
        new (out) CourseSound{{}, out, {}, {}};
        copy(out->unk_00, p);
        copy(out->unk_08, p + 8);
    }
    static_assert(offsetof(SoundSource, emitters) == 0x30 && sizeof(SoundEmitter) == 0x10);
    for (size_t group = 0; group < 5; ++group) {
        const u32 address = read(p, 0x14 + group * 4);
        const auto *d = s.ptr(address, 4);
        if (!d)
            return nullptr;
        const u32 count = read(d);
        if (!s.ptr(address, count + size_t(1), 4))
            return nullptr;
        auto *list = a.tail<SoundSourceList>(count ? count - 1 : 0, sizeof(SoundSource *));
        if (!list)
            return nullptr;
        if (!a.out)
            continue;
        new (list) SoundSourceList{int(count), {}};
        for (size_t i = 0; i < count; ++i) {
            const u32 saved = read(d, 4 + i * 4);
            const auto *head = s.ptr(saved, 0x30);
            auto *src = s.borrow<SoundSource>(saved, 0);
            if (!head || !src || !s.ptr(saved, 0x30 + size_t(read(head)) * sizeof(SoundEmitter)))
                return nullptr;
            list->items[i] = src;
        }
        out->groups[group] = list;
    }
    return out;
}

EnemyLines *enemy_lines(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 0x28))
        return nullptr;
    const Section s{f, p, 0};
    auto *out = a.take<EnemyLines>();
    if (!out || !a.out)
        return out;
    new (out) EnemyLines{read<s32>(p), read<s32>(p, 4), {}};
    static_assert(offsetof(Line, node) == 4 && sizeof(LineNode) == 0x28);
    for (size_t i = 0; i < 8; ++i) {
        const u32 saved = read(p, 8 + i * 4);
        if (!saved)
            continue;
        const auto *head = s.ptr(saved, 4);
        auto *line = s.borrow<Line>(saved, 0);
        if (!head || !line || !s.ptr(saved, 4 + size_t(read(head)) * sizeof(LineNode)))
            return nullptr;
        out->line[i] = line;
    }
    return out;
}

RaceMiniMapData *minimap(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 0x2c) || !tag(p, "GTCM"))
        return nullptr;
    const Section s{f, p, 0};
    auto *disk = s.ptr(read(p, 0x28), 4);
    auto *out = a.take<RaceMiniMapData>();
    auto *tex = disk ? texture(f, disk, a) : nullptr;
    if (!out || !tex)
        return nullptr;
    if (a.out) {
        new (out) RaceMiniMapData{{}, read<f32>(p, 0x18), read<f32>(p, 0x1c),
                                  read<f32>(p, 0x20), read<f32>(p, 0x24), tex};
        copy(out->unk_00, p);
    }
    return out;
}

CourseObjTable *gadgets(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 8))
        return nullptr;
    const u32 base = read(p), first = read(p, 4);
    if (first <= base || first - base < 8 || (first - base) % 4)
        return nullptr;
    const size_t count = (first - base - 4) / 4;
    if (!f.span(f.offset(p), count + 1, 4))
        return nullptr;
    auto *out = a.tail<CourseObjTable>(count - 1, sizeof(GadgetShape *));
    if (!out)
        return nullptr;
    if (a.out)
        new (out) CourseObjTable{base, u32(count), {}};
    const Section table{f, p, base};
    for (size_t i = 0; i < count; ++i) {
        const u32 saved = read(p, 4 + i * 4);
        if (!saved) {
            if (a.out)
                out->obj[i] = nullptr;
            continue;
        }
        auto *d = table.ptr(saved, 0xb0);
        if (!d)
            return nullptr;
        const Section shape{f, d, 0};
        auto *diskModel = shape.ptr(read(d, 0xac), 4);
        auto *obj = a.take<GadgetShape>();
        auto *m = diskModel ? model(f, diskModel, a) : nullptr;
        if (!obj || !m)
            return nullptr;
        if (a.out) {
            new (obj) GadgetShape{};
            static_assert(offsetof(GadgetShape, unk_9C) == 0x9c);
            memcpy(obj, d, 0xac);           // All fields except the model word.
            if (obj->count < 0)
                return nullptr;
            if (obj->count > 8) {
                printf("PC: course gadget shape %u: %d contact points, 8 kept\n", u32(i), obj->count);
                obj->count = 8;
            }
            obj->model = m;
            out->obj[i] = obj;
        }
    }
    return out;
}

SpriteModel *sprites(File f, u8 *p, Arena &a)
{
    if (!f.span(f.offset(p), 0x2c) || !tag(p, "BLBd"))
        return nullptr;
    const Section s{f, p, read(p, 4)};
    const u16 nParts = read<u16>(p, 0x10), nMaterials = read<u16>(p, 0x12);
    const u16 nSprites = read<u16>(p, 0x14), nPackets = read<u16>(p, 0x16);
    const u32 texSaved = read(p, 0x1c), matSaved = read(p, 0x20), extra = read(p, 8);
    auto *partsDisk = s.ptr(read(p, 0x18), nParts, 4);
    auto *matDisk = s.ptr(matSaved, nMaterials, 0x50);
    auto *spritesDisk = s.ptr(read(p, 0x24), nSprites, 0x10);
    auto *packetsDisk = s.ptr(read(p, 0x28), nPackets, 4);
    auto *out = a.take<SpriteModel>();
    auto *parts = nParts ? a.take<SpritePart *>(nParts) : nullptr;
    auto *mat = nMaterials ? a.take<GsMaterial>(nMaterials) : nullptr;
    auto *entries = nSprites ? a.take<Sprite>(nSprites) : nullptr;
    auto *packets = nPackets ? a.take<VifModel *>(nPackets) : nullptr;
    auto *texDisk = s.ptr(texSaved, 4);
    auto *tex = texDisk ? texture(f, texDisk, a) : nullptr;
    auto *unk08 = s.ptr(extra, 1);
    if (!out || (nParts && (!parts || !partsDisk)) || (nMaterials && (!mat || !matDisk)) ||
        (nSprites && (!entries || !spritesDisk)) || (nPackets && (!packets || !packetsDisk)) ||
        !tex || (extra && !unk08))
        return nullptr;
    for (size_t i = 0; i < nPackets; ++i) {
        const u32 saved = read(packetsDisk, i * 4);
        auto *disk = s.ptr(saved, 1);
        auto *vif = disk ? packet(f, disk, a) : nullptr;
        if (saved && !vif)
            return nullptr;
        if (a.out)
            packets[i] = vif;
    }
    if (!a.out)
        return out;

    static_assert(offsetof(SpritePart, e) == 4 && sizeof(SpriteEntry) == 0x10);
    for (size_t i = 0; i < nParts; ++i) {
        const u32 saved = read(partsDisk, i * 4);
        const auto *d = s.ptr(saved, 4);
        auto *part = s.borrow<SpritePart>(saved, 0);
        if (saved && (!d || !part || !s.ptr(saved, 4 + size_t(read<u16>(d)) * sizeof(SpriteEntry))))
            return nullptr;
        if (part) {
            for (size_t j = 0; j < part->count; ++j) {
                const u16 index = part->e[j].idx;
                if ((index & 0x8000) ? ((index & 0x7fff) >= nPackets) : index >= nSprites)
                    return nullptr;
            }
        }
        parts[i] = part;
    }
    for (size_t i = 0; i < nMaterials; ++i) {
        const auto *d = matDisk + i * 0x50;
        auto *m = new (mat + i) GsMaterial{};
        static_assert(offsetof(GsMaterial, shininess) == 0x40);
        memcpy(m, d, 0x44);                 // The four colors and shininess.
        m->x44.flags = d[0x44];
        const u32 saved = read(d, 0x48);
        m->x48.offset = s.ptr(saved, 1);
        if (saved && !m->x48.offset)
            return nullptr;
        m->shininessEnc = read(d, 0x4c);
    }
    for (size_t i = 0; i < nSprites; ++i) {
        const auto *d = spritesDisk + i * 0x10;
        const u32 uv = read(d, 8), colors = read(d, 0xc);
        auto *coords = s.borrow<f32>(uv, 8);
        auto *rgba = s.borrow<u32>(colors, 4);
        if ((uv && !coords) || (colors && !rgba))
            return nullptr;
        new (entries + i) Sprite{read<f32>(d), read<f32>(d, 4), coords, rgba};
    }
    new (out) SpriteModel{read(p), out, unk08, {}, nParts, nMaterials, nSprites, nPackets,
                          parts, tex, mat, entries, packets};
    copy(out->unk_0C, p + 0xc);
    return out;
}

// A single section can feed several course views. Preserve that identity
// rather than decoding separate mutable instances for the same saved word.
template<class T> struct Slot {
    size_t word;
    T *CourseData::*field;
    const char *name;
};

template<class T, size_t N> bool set_slots(const Section &s, Arena &a, CourseData &out,
                                           const Slot<T> (&slots)[N], T *(*decode)(File, u8 *, Arena &),
                                           const char *&error)
{
    for (size_t i = 0; i < N; ++i) {
        const u32 saved = read(s.start, slots[i].word);
        if (!saved)
            continue;
        size_t j = 0;
        while (j < i && read(s.start, slots[j].word) != saved)
            ++j;
        if (j != i) {
            out.*slots[i].field = out.*slots[j].field;
            continue;
        }
        auto *p = s.ptr(saved, 4);
        auto *data = p ? decode(s.file, p, a) : nullptr;
        if (!data) {
            error = slots[i].name;
            return false;
        }
        out.*slots[i].field = data;
    }
    return true;
}

CourseData *course(File f, Arena &a, const char *&error)
{
    error = "truncated CourseData header";
    auto *p = f.span(0, 0xa4);
    if (!p)
        return nullptr;
    static constexpr struct { size_t word; const char *name; } required[] = {
        {0x04, "missing GTM1 scenery"}, {0x70, "missing GTRW runway"},
        {0x74, "missing GTFX flares"}, {0x7c, "missing enemy lines"},
        {0x80, "missing Env0 environment"}, {0x84, "missing GTCM minimap"},
        {0x88, "missing GTRC replay cameras"},
    };
    for (const auto &r : required) {
        if (!read(p, r.word)) {
            error = r.name;
            return nullptr;
        }
    }
    const Section s{f, p, read(p)};
    auto *out = a.take<CourseData>();
    if (!out)
        return nullptr;
    // The sizing pass uses this local header only to track shared sections.
    CourseData measure{};
    auto &cd = a.out ? *new (out) CourseData{} : measure;
    cd.base = s.saved;
    copy(cd.unk_20, p + 0x20);
    copy(cd.unk_2C, p + 0x2c);
    copy(cd.unk_3C, p + 0x3c);
    static constexpr Slot<ModelSet> models[] = {
        {0x04, &CourseData::model04, "GTM1 scenery"}, {0x14, &CourseData::envModel, "GTM1 environment"},
        {0x24, &CourseData::model24, "GTM1 reflection A"}, {0x34, &CourseData::model34, "GTM1 reflection B"},
        {0x54, &CourseData::model54, "GTM1 backdrop"}, {0x58, &CourseData::model58, "GTM1 sky"},
        {0x5c, &CourseData::envSky, "GTM1 environment sky"}, {0x60, &CourseData::model60, "GTM1 mirror"},
        {0x6c, &CourseData::model6C, "GTM1 foreground"},
    };
    static constexpr Slot<VisionList> views[] = {
        {0x08, &CourseData::visionList, "Vls0 main"}, {0x0c, &CourseData::visionMirror, "Vls0 mirror"},
        {0x10, &CourseData::visionSub, "Vls0 sub"}, {0x18, &CourseData::envVision, "Vls0 environment"},
        {0x1c, &CourseData::visionMirrorAlt, "Vls0 alternate mirror"},
        {0x28, &CourseData::vis28, "Vls0 reflection A"}, {0x38, &CourseData::vis38, "Vls0 reflection B"},
    };
    if (!set_slots(s, a, cd, models, model, error) || !set_slots(s, a, cd, views, vision, error))
        return nullptr;
    const auto section = [&](auto &dst, size_t word, const char *name, auto decode) {
        const u32 saved = read(p, word);
        auto *disk = s.ptr(saved, 4);
        if (!saved || (disk && (dst = decode(f, disk, a))))
            return true;
        error = name;
        return false;
    };
    if (!section(cd.smokeTex, 0x68, "Tex1 smoke", texture) ||
        !section(cd.runway, 0x70, "GTRW runway", runway) ||
        !section(cd.flares, 0x74, "GTFX flares", flares) ||
        !section(cd.model78, 0x78, "BLBd billboards", sprites) ||
        !section(cd.enemyLine, 0x7c, "enemy lines", enemy_lines) ||
        !section(cd.miniMap, 0x84, "GTCM minimap", minimap) ||
        !section(cd.replay, 0x88, "GTRC replay cameras", cameras) ||
        !section(cd.sound, 0x8c, "CRSS ambient sound", sound) ||
        !section(cd.objs, 0x90, "gadget shape table / GTM1", gadgets))
        return nullptr;
    if (a.out && cd.objs) {
        for (u32 i = 0; i < cd.runway->objectCount; ++i) {
            const int index = cd.runway->objects[i].shape;
            if (index < 0 || u32(index) >= cd.objs->count || !cd.objs->obj[index]) {
                error = "GTRW gadget shape index";
                return nullptr;
            }
        }
    }

    // Pointer-free payloads stay in the original course arena. Retail only
    // relocates +0x64; it does not interpret the wet-track payload there.
    static_assert(sizeof(CourseEnv) == 0xf50 && sizeof(CourseDriveParam) == 0x20);
    cd.env = s.borrow<CourseEnv>(read(p, 0x80));
    if (!cd.env || !tag(reinterpret_cast<const u8 *>(cd.env), "Env0")) {
        error = "Env0 environment";
        return nullptr;
    }
    const u32 opaque = read(p, 0x64);
    cd.unk_64 = s.ptr(opaque, 4);
    if (opaque && !cd.unk_64) {
        error = "CourseData +0x64";
        return nullptr;
    }
    for (size_t i = 0; i < 4; ++i) {
        const u32 saved = read(p, 0x94 + i * 4);
        cd.driveParam[i] = s.borrow<CourseDriveParam>(saved);
        if (saved && !cd.driveParam[i]) {
            error = "AI drive parameters";
            return nullptr;
        }
    }
    return out;
}

template<class T, class Decode> T *materialize(void *data, size_t bytes, const char *&error, Decode decode)
{
    if (!data || !bytes) {
        error = "empty file";
        return nullptr;
    }
    const File f{static_cast<u8 *>(data), bytes};
    size_t embeddedSizes[64];
    Arena sizing{nullptr, SIZE_MAX, embeddedSizes};
    if (!decode(f, sizing))
        return nullptr;
    auto *mem = static_cast<u8 *>(memalign(kModelSetFileAlignment, sizing.used));
    if (!mem) {
        error = "no memory for native metadata";
        return nullptr;
    }
    Arena building{mem, sizing.used, embeddedSizes};
    auto *out = decode(f, building);
    if (!out)
        free(mem);
    else
        error = nullptr;
    return out;
}

} // namespace

CourseData *course_data_from_file(void *file, size_t bytes, const char *&error)
{
    return materialize<CourseData>(file, bytes, error, [&](File f, Arena &a) { return course(f, a, error); });
}

CourseCamera *course_camera_from_file(void *file, size_t bytes, const char *&error)
{
    error = "GTRC cameras";
    return materialize<CourseCamera>(file, bytes, error, [](File f, Arena &a) { return cameras(f, f.data, a); });
}
#endif
