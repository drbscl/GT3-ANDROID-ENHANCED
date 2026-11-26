#include "game/menu/framework/menu_texture_inflate.h"

#if UINTPTR_MAX > UINT32_MAX
#include "engine/pdistd/T537_gzip_inflate.h"
#include "engine/pgl/G001_flare.h"
#include "engine/pgl/tex1_file.h"
#include "game/menu/framework/T204_menu_heap.h"

namespace gt2k_menu {
Tex1Image *inflate_menu_tex1(const void *gz, uint32_t size, void **inflated)
{
    *inflated = nullptr;
    if (!gz || !size)
        return nullptr;
    void *raw = menu_heap_allocate(size, 16);
    if (!raw)
        return nullptr;
    {
        GZIP::InflateBase inflater(raw, gz, size);
        if (inflater.stopped != GZIP::GZ_STOP_NONE || inflater.out != static_cast<u8 *>(raw) + size) {
            menu_heap_free(raw);
            return nullptr;
        }
    }
    const auto bytes = tex1_file_size(raw, size, 0);
    void *storage = bytes ? menu_heap_allocate(static_cast<uint32_t>(bytes), 16) : nullptr;
    Tex1Image *image = storage ? tex1_file_build(storage, bytes, raw, size, 0) : nullptr;
    if (!image || !image->nTex) {
        if (storage)
            menu_heap_free(storage);
        menu_heap_free(raw);
        return nullptr;
    }
    *inflated = raw;
    return image;
}

void release_menu_tex1(Tex1Image *image, void *inflated)
{
    if (image) {
        tex1_overflow(image, 0);
        menu_heap_free(image);
    }
    if (inflated)
        menu_heap_free(inflated);
}
} // namespace gt2k_menu
#endif
