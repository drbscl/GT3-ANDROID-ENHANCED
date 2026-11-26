#pragma once

#include "engine/io/T503_vol_thread.h"
#include "libc.h"
#include "platform/log.h"

#if UINTPTR_MAX > UINT32_MAX
// Metadata and the payload have the same owner; the decoder borrows the
// original texels or DMA packets instead of duplicating them.
template<class Size, class Build>
auto load_effect_asset(const char *path, void *&payload, Size measure, Build build)
{
    const int size = file_read_payload_size(path, 1);
    if (size <= 0)
        pclog::fatal("Invalid effect file size for '%s'", path);
    payload = file_read_blocking(path, nullptr, 0, 1, &vol_device_object);
    const size_t bytes = payload ? measure(payload, size, 0) : 0;
    void *metadata = bytes ? memalign(64, bytes) : nullptr;
    auto *result = metadata ? build(metadata, bytes, payload, size, 0) : nullptr;
    if (!result) {
        free(metadata);
        free(payload);
        payload = nullptr;
        pclog::fatal("Could not decode effect file '%s'", path);
    }
    return result;
}
#endif
