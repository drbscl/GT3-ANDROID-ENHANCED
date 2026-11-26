#include "engine/pgl/vif_model_file.h"
#include "engine/pgl/G001_flare.h"
#include "engine/pgl/native/vif_model.h"

#include <cstring>
#include <new>

namespace {

size_t materialize(VifModel *model, size_t capacity, const uint8_t *file, size_t bytes, size_t offset)
{
    using gt3vif::VifModelHeader;
    using gt3vif::VifPartRecord;
    if (!file || offset > bytes || bytes - offset < sizeof(VifModelHeader))
        return 0;
    VifModelHeader disk;
    std::memcpy(&disk, file + offset, sizeof(disk));
    if (disk.nParts > (bytes - offset - sizeof(disk)) / sizeof(VifPartRecord))
        return 0;
    const size_t needed = sizeof(VifModel) + (disk.nParts > 0 ? disk.nParts - 1 : 0) * sizeof(VifPart);
    if (model && needed > capacity)
        return 0;

    // The saved addresses are relative to the model's saved `self`, not to
    // the outer asset. A DMA packet can precede its model header.
    const auto range = [&](uint32_t address, size_t span) -> const uint8_t * {
        const int64_t at = static_cast<int64_t>(offset) + address - disk.self;
        if (at < 0 || static_cast<uint64_t>(at) >= bytes || span > bytes - static_cast<size_t>(at))
            return nullptr;
        return file + at;
    };
    const void *ptr04 = disk.ptr04 ? range(disk.ptr04, 1) : nullptr;
    if (disk.ptr04 && !ptr04)
        return 0;
    if (model)
        new (model) VifModel{model, const_cast<void *>(ptr04), disk.mode, disk.scaleFlags, disk.nParts, disk.nVerts, disk.nPrims, {}};
    for (unsigned i = 0; i < disk.nParts; ++i) {
        VifPartRecord part;
        std::memcpy(&part, file + offset + sizeof(disk) + i * sizeof(part), sizeof(part));
        auto *data = range(part.data, size_t(part.qwc) * 16);
        if (!data || reinterpret_cast<uintptr_t>(data) % alignof(u32))
            return 0;
        if (model)
            new (model->part + i) VifPart{reinterpret_cast<u32 *>(const_cast<uint8_t *>(data)), part.qwc, part.tex};
    }
    return needed;
}

} // namespace

size_t vif_model_file_size(const void *file, size_t bytes, size_t offset)
{
    return materialize(nullptr, 0, static_cast<const uint8_t *>(file), bytes, offset);
}

VifModel *vif_model_file_build(void *storage, size_t capacity, void *file, size_t bytes, size_t offset)
{
    if (!storage || reinterpret_cast<uintptr_t>(storage) % alignof(VifModel))
        return nullptr;
    auto *model = static_cast<VifModel *>(storage);
    return materialize(model, capacity, static_cast<uint8_t *>(file), bytes, offset) ? model : nullptr;
}
