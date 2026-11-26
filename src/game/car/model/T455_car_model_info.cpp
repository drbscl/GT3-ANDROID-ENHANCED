/* T455_car_model_info.cpp - CarModelInfo, the car's description in its
 * model file (unit u102). */
#include "engine/gfx/model_set_internal.h"
#include "game/car/model/T455_car_model_info.h"
#include "game/camera/onboard_camera_internal.h"
#include "game/effects/T159_flare.h"

namespace {
struct DiskCarModelInfo {
    u8 header[4];
    u32 base;
    u8 unknown[12];
    CarAxleSpec axles[2];
    s32 defaultTire;
    struct Table { s32 count; u32 address; };
    Table lampsA, lampsB, lampsC, sparks, tableD, mounts;
    u32 tires;
};
static_assert(sizeof(DiskCarModelInfo) == 0x74 && sizeof(CarLamp) == 0x80 && sizeof(CameraMount) == 0x40);

template <class T>
bool table(void *file, size_t bytes, size_t offset, u32 base, DiskCarModelInfo::Table disk, T *&out)
{
    if (disk.count == 0)
        return true;
    if (disk.count < 0 || disk.address < base)
        return false;
    const size_t relative = disk.address - base;
    if (relative > bytes - offset || size_t(disk.count) > (bytes - offset - relative) / sizeof(T))
        return false;
    auto *at = static_cast<u8 *>(file) + offset + relative;
    if (reinterpret_cast<uintptr_t>(at) % alignof(T))
        return false;
    out = reinterpret_cast<T *>(at);
    return true;
}
} // namespace

bool carmodelinfo_decode(void *file, size_t bytes, size_t offset, CarModelInfo &out)
{
    if (!file || offset > bytes || bytes - offset < sizeof(DiskCarModelInfo))
        return false;
    DiskCarModelInfo disk;
    memcpy(&disk, static_cast<const u8 *>(file) + offset, sizeof(disk));
    CarModelInfo info{};
    memcpy(info.unk_00, disk.header, sizeof(disk.header));
    memcpy(info.unk_08, disk.unknown, sizeof(disk.unknown));
    memcpy(info.axles, disk.axles, sizeof(disk.axles));
    info.defaultTire = disk.defaultTire;
    info.lampCountA = disk.lampsA.count;
    info.lampCountB = disk.lampsB.count;
    info.lampCountC = disk.lampsC.count;
    info.sparkCount = disk.sparks.count;
    info.countD = disk.tableD.count;
    info.mountCount = disk.mounts.count;
    u8 *opaque = nullptr;
    if (!table(file, bytes, offset, disk.base, disk.lampsA, info.lampsA) ||
        !table(file, bytes, offset, disk.base, disk.lampsB, info.lampsB) ||
        !table(file, bytes, offset, disk.base, disk.lampsC, info.lampsC) ||
        !table(file, bytes, offset, disk.base, disk.sparks, info.sparks) ||
        !table(file, bytes, offset, disk.base, disk.tableD, opaque) ||
        !table(file, bytes, offset, disk.base, disk.mounts, info.mounts) ||
        !table(file, bytes, offset, disk.base, {disk.tires ? 16 : 0, disk.tires}, info.tires))
        return false;
    info.tableD = opaque;
    out = info;
    out.base = &out;
    return true;
}

/* base is set before the zero-delta test.  Each table is relocated only
 * when its count is non-zero (the tyre table at +0x70 when its offset
 * is). */
// FUNC 0x00227168 carmodelinfo_relocate
void carmodelinfo_relocate(CarModelInfo *info)
{
    int delta = (u8 *)info - (u8 *)info->base;

    info->base = info;
    if (delta == 0)
        return;
    if (info->lampCountA != 0)
        U102_RELOC(info->lampsA, delta);
    if (info->lampCountB != 0)
        U102_RELOC(info->lampsB, delta);
    if (info->lampCountC != 0)
        U102_RELOC(info->lampsC, delta);
    if (info->sparkCount != 0)
        U102_RELOC(info->sparks, delta);
    if (info->countD != 0)
        U102_RELOC(info->tableD, delta);
    if (info->mountCount != 0)
        U102_RELOC(info->mounts, delta);
    if (info->tires != NULL)
        U102_RELOC(info->tires, delta);
}

/* The tyre file number of part 0x38 .. 0x42 (8 of them: 0x3A, 0x3C and
 * 0x3E are not tyre parts; a jump table of 11 cases @0x00341350), from the
 * second half of the table when flag != 0 (movn); defaultTire without a
 * table or for another part. */
// FUNC 0x00227220 carmodelinfo_tire
int carmodelinfo_tire(CarModelInfo *info, int part, int flag)
{
    int *table = info->tires;
    int *entry;
    int slot;

    if (table == NULL)
        return info->defaultTire;
    switch (part) {
    case 0x38: slot = 0; break;
    case 0x39: slot = 1; break;
    case 0x3B: slot = 2; break;
    case 0x3D: slot = 3; break;
    case 0x3F: slot = 4; break;
    case 0x40: slot = 5; break;
    case 0x41: slot = 6; break;
    case 0x42: slot = 7; break;
    default:
        return info->defaultTire;
    }
    if (flag != 0)
        slot += 8;
    /* the entry's address in a local: addu table, index as retail (a
     * direct table[slot] adds index + table) */
    entry = &table[slot];
    return *entry;
}
