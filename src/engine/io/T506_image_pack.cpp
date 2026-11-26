/* T506 - image packs (.imgs files, ? name) (u111).  0x00242058..0x00242298.
 *
 * A pack is loaded whole (file_read_blocking, unpacked), then relocated in
 * place: the offset of the first image becomes a pointer, and each entry's
 * image index becomes a pointer to that image (walking the Tex1 images by
 * their size field), relocated by tex1_relocate.  Entries are sorted by
 * name and found by binary search; "00no_texture" stands in for a missing
 * name.
 */
#include "engine/io/file_loader_internal.h"
#include "engine/io/T506_image_pack.h"
#if UINTPTR_MAX > UINT32_MAX
#include "engine/pgl/tex1_file.h"

#include <new>
#include <vector>
#endif
#ifdef _WIN32
#include "game/app/pc_image_pack.h"         /* PC (2026-11-08): the pack's folder of PNG files */
#endif

#if UINTPTR_MAX > UINT32_MAX
namespace {
struct Image {
    size_t offset, at, bytes;
};

u32 word(const u8 *p)
{
    return u32(p[0]) | u32(p[1]) << 8 | u32(p[2]) << 16 | u32(p[3]) << 24;
}

ImagePack *load_native(u8 *raw, size_t bytes)
{
    constexpr size_t header = 0x10, entry = 0x40, texHeader = 0x30;
    constexpr size_t metadataLimit = 16 * 1024 * 1024;
    if (bytes < header || memcmp(raw, "IMGS", 4) != 0)
        return nullptr;
    const u32 count = word(raw + 8), first = word(raw + 12);
    if (first < header || first > bytes || count > (first - header) / entry)
        return nullptr;
    size_t storage = sizeof(ImagePack) + (count > 0 ? count - 1 : 0) * sizeof(ImagePackEntry);
    if (storage > metadataLimit)
        return nullptr;
    u32 lastIndex = 0;
    for (u32 i = 0; i < count; ++i) {
        const u8 *name = raw + header + i * entry;
        if (!memchr(name, 0, 0x3c))
            return nullptr;
        const u32 index = word(name + 0x3c);
        if (index > (bytes - first) / texHeader)
            return nullptr;
        if (index > lastIndex)
            lastIndex = index;
    }
    std::vector<Image> images;
    for (size_t off = first; count && images.size() <= lastIndex;) {
        if (off > bytes || bytes - off < texHeader)
            return nullptr;
        const size_t n = tex1_file_size(raw, bytes, off);
        const u32 step = word(raw + off + 0xc);
        storage = (storage + 15) & ~size_t(15);
        if (!n || n > metadataLimit - storage || step < texHeader || step > bytes - off)
            return nullptr;
        images.push_back({off, storage, n});
        storage += n;
        off += step;
    }
    auto *mem = static_cast<u8 *>(memalign(16, storage));
    if (!mem)
        return nullptr;
    auto *pack = new (mem) ImagePack{};
    memcpy(pack->unk_00, raw, sizeof(pack->unk_00));
    pack->count = count;
    pack->images = raw + first;
    pack->backing = raw;
    for (const auto &image : images) {
        if (!tex1_file_build(mem + image.at, image.bytes, raw, bytes, image.offset)) {
            free(pack);
            return nullptr;
        }
    }
    for (u32 i = 0; i < count; ++i) {
        const u8 *name = raw + header + i * entry;
        auto *e = new (pack->entries + i) ImagePackEntry;
        memcpy(e->name, name, sizeof(e->name));
        e->image = reinterpret_cast<Tex1Image *>(mem + images[word(name + 0x3c)].at);
    }
    return pack;
}
} // namespace
#else
static Tex1Image *image_pack_nth(ImagePack *pack, int index);
static void image_pack_entry_relocate(ImagePackEntry *entry, ImagePack *pack);
static void image_pack_relocate(ImagePack *pack);
#endif

static ImagePackEntry *image_pack_bsearch(ImagePackEntry *entries, int count, const char *key);

// FUNC 0x00242058 image_pack_load
//   ? name.  Loads path (buffer allocated) and relocates it.  Caller:
//   0x00191830.
//   PC (2026-11-08): the pack's folder of PNG files first, built into the
//   same file form (game/app/pc_image_pack.h); the pack file when there is
//   none.
ImagePack *image_pack_load(const char *path)
{
#if UINTPTR_MAX > UINT32_MAX
    const int bytes = file_read_payload_size(path, 1);
    if (bytes <= 0)
        return nullptr;
    auto *raw = static_cast<u8 *>(file_read_blocking(path, nullptr, 0, 1, &vol_device_object));
    if (!raw)
        return nullptr;
    auto *pack = load_native(raw, bytes);
    if (!pack)
        free(raw);
#else
#ifdef _WIN32
    auto *pack = static_cast<ImagePack *>(pc_image_pack_folder(path));
    if (!pack)
        pack = static_cast<ImagePack *>(file_read_blocking(path, nullptr, 0, 1, &vol_device_object));
#else
    auto *pack = static_cast<ImagePack *>(file_read_blocking(path, nullptr, 0, 1, &vol_device_object));
#endif
    if (pack)
        image_pack_relocate(pack);
#endif
    return pack;
}

// FUNC 0x002420A0 image_pack_free
//   ? name.  free(pack).  No callers.
void image_pack_free(ImagePack *pack)
{
#if UINTPTR_MAX > UINT32_MAX
    if (pack)
        free(pack->backing);
#endif
    free(pack);
}

#if UINTPTR_MAX <= UINT32_MAX
// FUNC 0x002420C0 image_pack_nth
//   ? name.  The index-th image (index <= 0: the first).
Tex1Image *image_pack_nth(ImagePack *pack, int index)
{
    Tex1Image *image = (Tex1Image *)pack->images;

    for (int i = 0; i < index; i++)
        image = (Tex1Image *)((u8 *)image + image->size);
    return image;
}

// FUNC 0x002420F0 image_pack_entry_relocate
//   ? name.  The entry's index -> its image, then tex1_relocate.
void image_pack_entry_relocate(ImagePackEntry *entry, ImagePack *pack)
{
    entry->image = image_pack_nth(pack, (int)entry->image);
    tex1_relocate(entry->image);
}

// FUNC 0x00242128 image_pack_relocate
//   ? name.  images += pack, then every entry.
void image_pack_relocate(ImagePack *pack)
{
    int i;

    pack->images += (u32)pack;
    for (i = 0; i < pack->count; i++)
        image_pack_entry_relocate(&pack->entries[i], pack);
}
#endif

// FUNC 0x00242198 image_pack_find
//   The image named name, else the one named "00no_texture", else NULL.
//   Callers: 0x00195208, 0x001965A8, 0x0019D030.
Tex1Image *image_pack_find(ImagePack *pack, const char *name)
{
    if (!pack)
        return nullptr;
    ImagePackEntry *entry = image_pack_bsearch(pack->entries, pack->count, name);

    if (entry != NULL)
        return entry->image;
    entry = image_pack_bsearch(pack->entries, pack->count, "00no_texture");
    if (entry == NULL)
        return NULL;
    return entry->image;
}

// FUNC 0x00242200 image_pack_bsearch
//   ? name.  Binary search of count entries sorted by name (signed char
//   compare, as strcmp on lb).  Tail-recursive: egcs turns the self-calls
//   into jumps.  The shape of the other name searches (u064's
//   findValidFuncData, ref/matching/u064/notes.md): the new count in a
//   variable tested before the call, the character loop left by returns
//   and a break, `return entry' after it.
ImagePackEntry *image_pack_bsearch(ImagePackEntry *entries, int count, const char *key)
{
    if (count <= 0)
        return 0;
    ImagePackEntry *entry = &entries[count / 2];
    const char *name = entry->name;
    for (int i = 0; ; i++) {
        if ((s8)key[i] != (s8)name[i]) {
            if ((s8)key[i] < (s8)name[i]) {
                int n = count / 2;
                if (n <= 0)
                    return 0;
                return image_pack_bsearch(entries, n, key);
            }
            int n = count - count / 2 - 1;
            if (n <= 0)
                return 0;
            return image_pack_bsearch(entry + 1, n, key);
        }
        if (key[i] == '\0')
            break;
    }
    return entry;
}
