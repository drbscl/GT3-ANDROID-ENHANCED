/* T453_vision_list.cpp - VisionList, the course's visibility grid (unit
 * u102).
 *
 * A grid of nx * nz cells over the course (x, z); each cell is a
 * NULL-terminated list of points (VisionPoint: the parts visible from there
 * and x, y, z).  vision_nearest finds the point of the cell under (x, z)
 * nearest to (x, y, z).
 */
#include "engine/gfx/model_set_internal.h"
#include "game/course/T453_vision_list.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <new>

#if UINTPTR_MAX == UINT32_MAX

/* Relocates in place.  Unlike the model files, cells and points are
 * relocated without a NULL test, and the delta is applied even when 0.
 * (delta + p: U102_RELOC_DP.) */
// FUNC 0x00226860 vision_relocate
void vision_relocate(VisionList *v)
{
    int nx = v->nx;
    int nz = v->nz;
    int delta = (u8 *)v - (u8 *)v->base;
    int cell, left;
    VisionPoint *pt;

    v->base = v;
    U102_RELOC_DP(v->cells, delta);
    for (cell = 0; cell < nx * nz; cell++) {
        if (v->cells[cell] != NULL) {
            VisionPoint **list;
            U102_RELOC_DP(v->cells[cell], delta);
            for (list = v->cells[cell]; *list != NULL; list++)
                U102_RELOC_DP(*list, delta);
        }
    }
    U102_RELOC_DP(v->points, delta);
    pt = v->points;
    for (left = v->nPoints; left > 0; left--) {
        U102_RELOC_DP(pt->parts, delta);
        pt++;
    }
}
#endif

namespace {

struct VisionHeader {
    u32 magic, base;
    u8 unk08[8];
    u16 nx, nz;
    u32 cells;
    f32 minX, minZ;
    u8 unk20[8];
    f32 scaleX, scaleZ;
    u32 nPoints, points;
};
struct VisionPointRecord {
    u32 parts;
    f32 x, y, z;
};
static_assert(sizeof(VisionHeader) == 0x38);
static_assert(sizeof(VisionPointRecord) == 0x10);

size_t materialize(VisionList *view, size_t capacity, u8 *file, size_t bytes, size_t offset)
{
    if (!file || offset > bytes || bytes - offset < sizeof(VisionHeader) || bytes > PTRDIFF_MAX)
        return 0;
    VisionHeader h;
    std::memcpy(&h, file + offset, sizeof(h));
    if (h.magic != 0x30736c56 || !h.nx || !h.nz || !h.nPoints || h.nPoints > INT32_MAX ||
        !std::isfinite(h.minX) || !std::isfinite(h.minZ) ||
        !std::isfinite(h.scaleX) || !std::isfinite(h.scaleZ) || h.scaleX <= 0 || h.scaleZ <= 0)
        return 0;
    const auto resolve = [&](u32 address, size_t count, size_t stride) -> u8 * {
        const int64_t at = int64_t(offset) + address - h.base;
        if (at < 0 || uint64_t(at) > bytes || count > (bytes - size_t(at)) / stride)
            return nullptr;
        return file + at;
    };
    const size_t cellsCount = size_t(h.nx) * h.nz;
    const auto *cells = resolve(h.cells, cellsCount, sizeof(u32));
    const auto *points = resolve(h.points, h.nPoints, sizeof(VisionPointRecord));
    if (!cells || !points)
        return 0;
    size_t needed = sizeof(VisionList);
    const auto reserve = [&](size_t count, size_t stride) {
        if (count > (std::numeric_limits<size_t>::max() - needed) / stride ||
            (view && count > (capacity - needed) / stride))
            return false;
        needed += count * stride;
        return true;
    };
    if ((view && capacity < needed) || !reserve(h.nPoints, sizeof(VisionPoint)) ||
        !reserve(cellsCount, sizeof(VisionPoint **)))
        return 0;
    VisionPoint *nativePoints = view ? reinterpret_cast<VisionPoint *>(view + 1) : nullptr;
    auto *nativeCells = view ? reinterpret_cast<VisionPoint ***>(nativePoints + h.nPoints) : nullptr;
    for (size_t i = 0; i < h.nPoints; ++i) {
        VisionPointRecord point;
        std::memcpy(&point, points + i * sizeof(point), sizeof(point));
        auto *parts = resolve(point.parts, 1, sizeof(u16));
        if (!parts || uintptr_t(parts) % alignof(u16))
            return 0;
        u16 count;
        std::memcpy(&count, parts, sizeof(count));
        if (!resolve(point.parts, size_t(count) + 1, sizeof(u16)))
            return 0;
        if (view)
            new (nativePoints + i) VisionPoint{reinterpret_cast<u16 *>(parts), point.x, point.y, point.z};
    }
    for (size_t i = 0; i < cellsCount; ++i) {
        u32 address;
        std::memcpy(&address, cells + i * sizeof(address), sizeof(address));
        auto *list = address ? resolve(address, 1, sizeof(u32)) : nullptr;
        if (address && !list)
            return 0;
        if (view) {
            auto *begin = list ? reinterpret_cast<VisionPoint **>(reinterpret_cast<u8 *>(view) + needed) : nullptr;
            new (nativeCells + i) VisionPoint **(begin);
        }
        if (!list)
            continue;
        auto *const end = file + bytes;
        for (;;) {
            if (size_t(end - list) < sizeof(u32))
                return 0;
            u32 point;
            std::memcpy(&point, list, sizeof(point));
            list += sizeof(point);
            const size_t slot = needed;
            if (!reserve(1, sizeof(VisionPoint *)))
                return 0;
            size_t index = 0;
            if (point) {
                if (point < h.points || (point - h.points) % sizeof(VisionPointRecord))
                    return 0;
                index = (point - h.points) / sizeof(VisionPointRecord);
                if (index >= h.nPoints)
                    return 0;
            }
            if (view)
                new (reinterpret_cast<u8 *>(view) + slot) VisionPoint *(point ? nativePoints + index : nullptr);
            if (!point)
                break;
        }
    }
    if (view)
        new (view) VisionList{h.magic, view, {}, h.nx, h.nz, nativeCells, h.minX, h.minZ, {},
                              h.scaleX, h.scaleZ, int(h.nPoints), nativePoints};
    return needed;
}

} // namespace

size_t vision_file_size(const void *file, size_t bytes, size_t offset)
{
    return materialize(nullptr, 0, const_cast<u8 *>(static_cast<const u8 *>(file)), bytes, offset);
}

VisionList *vision_file_build(void *storage, size_t capacity, void *file, size_t bytes, size_t offset)
{
    if (!storage || uintptr_t(storage) % alignof(VisionList))
        return nullptr;
    auto *view = static_cast<VisionList *>(storage);
    return materialize(view, capacity, static_cast<u8 *>(file), bytes, offset) ? view : nullptr;
}

/* The point of the cell under (x, z) nearest to (x, y, z) (the first point
 * of the cell if none is nearer than FLT_MAX).
 * The loop is hand-tuned with inline asm in the original: each step
 * prefetches the next point (pref, twice), sums the squares on the FPU
 * accumulator (mula.s / madda.s / madd.s, which egcs never emits) and keeps
 * the minimum with min.s; the better test is on the bits of
 * bestDist - dist (> 0 as an integer).  The asm statements are volatile
 * (barriers), so the C between them stays where it is written: retail
 * steps the list between the mula.s and the madda.s.  The next point is
 * read into its own variable at the end of the loop (retail tests it and
 * copies it to pt in the delay slot).  GCC 14 computes the same in C. */
// FUNC 0x00226950 vision_nearest
VisionPoint *vision_nearest(VisionList *v, f32 x, f32 y, f32 z)
{
    int nx = v->nx;
    int nz = v->nz;
    int ix = (int)((x - v->minX) * (f32)nx * v->scaleX);
    int iz = (int)((z - v->minZ) * (f32)nz * v->scaleZ);
    VisionPoint **list;
    VisionPoint *best, *pt;
    f32 bestDist;

    if (ix < 0)
        ix = 0;
    else if (nx - 1 < ix)
        ix = nx - 1;
    if (iz < 0)
        iz = 0;
    else if (nz - 1 < iz)
        iz = nz - 1;

    bestDist = 3.40282347e+38f;             /* [0x00352AF4] FLT_MAX */
    list = v->cells[size_t(iz) * nx + ix];
    if (list == nullptr)
        return nullptr;
    best = list[0];
    pt = best;
    if (best != NULL) for (;;) {
        union { f32 f; s32 i; } diff;
        f32 dx = pt->x - x;
        f32 dy = pt->y - y;
        f32 dz = pt->z - z;
        f32 dist;
        VisionPoint *next = list[1];        /* may be NULL (pref does not fault) */
        if (next != nullptr) {
            __builtin_prefetch(&next->x);
            __builtin_prefetch(&next->z);
        }
        list++;
        dist = dx * dx + dy * dy + dz * dz;
        diff.f = bestDist - dist;
        bestDist = bestDist < dist ? bestDist : dist;
        {
            int better = diff.i > 0;
            if (better)
                best = pt;
        }
        {
            VisionPoint *next = *list;
            pt = next;
            if (next == NULL)
                break;
        }
    }
    return best;
}

// FUNC 0x00226A60 vision_point
VisionPoint *vision_point(VisionList *v, int i)
{
    return &v->points[i];
}

/* A native point index (the original used the byte difference / 16). */
// FUNC 0x00226A70 vision_nearest_index
u32 vision_nearest_index(VisionList *v, f32 x, f32 y, f32 z)
{
    VisionPoint *pt = vision_nearest(v, x, y, z);
    return pt ? u32(pt - v->points) : UINT32_MAX;
}
