/* T243 - relocation of a loaded .pmb layout file (0x001C7BB8..0x001C7FE0):
 * pages -> their items and layers -> the layers' items and object items
 * (and each item's type, active item, texture record, vertex colours and
 * text), then the textures and their TEX1 images.  Every pointer is stored
 * as an offset from the file start (PageLayout::readFile, T229).  The
 * records are T229's: MenuLayoutData, MenuPage, MenuLayer, MenuLayoutItem
 * (u069's first pass called them MenuArchiveFile, MenuLayer, MenuGroup,
 * MenuResource).  RELOC: menu_links_internal.h.
 *
 * 32-bit builds relocate in place. Wide-pointer builds expand the pointer
 * records into an arena and borrow data that already has its native layout.
 *
 * Data: none in retail but the frame info (no .rodata, no type name). */
#include "game/menu/framework/T229_page_layout.h"          /* the records, ITEM_*, relocate_archive */
#include "game/menu/framework/T213_menu_texture.h"         /* gt2k_menu::MenuTexture (not Item's header: retail's
                                               T243 has no type name) */
#include "engine/pgl/G001_flare.h"                /* tex1_relocate, Tex1Image */
#if UINTPTR_MAX <= UINT32_MAX
#include "game/menu/framework/menu_links_internal.h"      /* RELOC */
#else
#include "engine/pgl/tex1_file.h"
#include <limits.h>
#include <new>
#include <string.h>
#endif

namespace gt2k_menu {
#if UINTPTR_MAX <= UINT32_MAX

/* The type record of an object item: its name (the hook's). */
// FUNC 0x001C7BB8 gt2k_menu::relocate_item_type
void relocate_item_type(void *base, MenuItemType *t)
{
    long off;

    RELOC(base, off, t->name);
}

// FUNC 0x001C7BC8 gt2k_menu::relocate_text
void relocate_text(void *base, MenuText *t)
{
    long off;

    RELOC(base, off, t->text);
    RELOC(base, off, t->font);
}

/* By the item's flags: the type record (flags & 0x30000 == 0x10000), the
 * active item (recursively), the texture record, the vertex colours, the
 * text.  Exact (and relocate_layer / _page / _archive) with RELOC's one
 * `off' local (menu_links_internal.h): retail keeps the flags in $a2 and loads the text's
 * offset into $v0; in the others it loads a list's offset into $a1 and
 * sign-extends into $v0.  An inline helper with a `long' parameter tied
 * the two (95.0 / 99.1 / 99.1 / 97.7%). */
// FUNC 0x001C7BF0 gt2k_menu::relocate_item
void relocate_item(void *base, MenuLayoutItem *item)
{
    long off;

    if ((item->flags & ITEM_TYPE_MASK) == ITEM_HAS_TYPE) {
        RELOC(base, off, item->type);
        relocate_item_type(base, item->type);
    }
    if (item->flags & ITEM_HAS_ACTIVE) {
        RELOC(base, off, item->active);
        relocate_item(base, item->active);
    }
    if (item->flags & ITEM_HAS_TEXTURE)
        RELOC(base, off, item->uv);
    if (item->flags & ITEM_HAS_COLORS)
        RELOC(base, off, item->colors);
    if (item->flags & ITEM_HAS_TEXT) {
        RELOC(base, off, item->text);
        relocate_text(base, item->text);
    }
}

/* A layer: its plain items, then its object items. */
// FUNC 0x001C7CE0 gt2k_menu::relocate_layer
void relocate_layer(void *base, MenuLayer *l)
{
    long off;

    RELOC(base, off, l->items);
    for (int i = 0; i < l->itemCount; i++) {
        RELOC(base, off, l->items[i]);
        relocate_item(base, l->items[i]);
    }
    RELOC(base, off, l->objects);
    for (int i = 0; i < l->objectCount; i++) {
        RELOC(base, off, l->objects[i]);
        relocate_item(base, l->objects[i]);
    }
}

/* A page: its own items, then its layers. */
// FUNC 0x001C7DC8 gt2k_menu::relocate_page
void relocate_page(void *base, MenuPage *p)
{
    long off;

    RELOC(base, off, p->items);
    for (int i = 0; i < p->itemCount; i++) {
        RELOC(base, off, p->items[i]);
        relocate_item(base, p->items[i]);
    }
    RELOC(base, off, p->layers);
    for (int i = 0; i < p->layerCount; i++) {
        RELOC(base, off, p->layers[i]);
        relocate_layer(base, p->layers[i]);
    }
}

/* The pages, then the textures: data relocated, and a "Tex1" image (magic
 * read byte by byte, little-endian 0x31786554) relocated inside by
 * tex1_relocate.  Caller PageLayout::readFile (0x001C2448). */
// FUNC 0x001C7EB0 gt2k_menu::relocate_archive
void relocate_archive(void *base, MenuLayoutData *data)
{
    long off;

    RELOC(base, off, data->pages);
    for (int i = 0; i < data->pageCount; i++) {
        RELOC(base, off, data->pages[i]);
        relocate_page(base, data->pages[i]);
    }
    RELOC(base, off, data->textures);
    for (int i = 0; i < data->textureCount; i++) {
        RELOC(base, off, data->textures[i].data);
        const u8 *image = (const u8 *)data->textures[i].data;
        u32 magic = image[0] | (image[1] << 8) | (image[2] << 16) | (image[3] << 24);
        if (magic == 0x31786554)            /* "Tex1" */
            tex1_relocate((Tex1Image *)data->textures[i].data);
    }
}
#else
namespace {

constexpr size_t kHeader = 0x10;
constexpr size_t kName = 0x40;
constexpr size_t kPageLayer = 0x50;
constexpr size_t kItem = 0x6c;
constexpr size_t kItemPrefix = 0x58;
constexpr size_t kTextPrefix = 8;
constexpr size_t kUV = 0x24;                /* texture index and four UV pairs */
constexpr size_t kTexture = 8;
constexpr u32 kTex1Magic = 0x31786554;
constexpr size_t kTex1Align = alignof(Tex1Image) > alignof(GsTexRegs)
    ? alignof(Tex1Image) : alignof(GsTexRegs);

static_assert(offsetof(MenuLayoutItem, flags) == kName &&
              offsetof(MenuLayoutItem, h) == kItemPrefix - sizeof(f32) &&
              offsetof(MenuLayoutItem, type) >= kItemPrefix);
static_assert(offsetof(MenuText, color) == 4 && offsetof(MenuText, text) >= kTextPrefix);
static_assert(sizeof(MenuUV) == 0x1c && offsetof(MenuUV, v1) == 0x18);
static_assert(kTex1Align >= alignof(MenuLayoutData));

struct LayoutArena {
    u8 *storage;
    size_t capacity;
    size_t used = 0;

    bool take(size_t size, size_t alignment, void *&out)
    {
        const size_t padding = (0 - used) & (alignment - 1);
        if (padding > capacity - used || size > capacity - used - padding)
            return false;
        used += padding;
        out = storage ? storage + used : nullptr;
        used += size;
        return true;
    }

    template <class T>
    bool take(T *&out, size_t count = 1)
    {
        out = nullptr;
        if (count == 0)
            return true;
        void *memory;
        if (count > SIZE_MAX / sizeof(T) || !take(count * sizeof(T), alignof(T), memory))
            return false;
        if (memory)
            out = ::new (memory) T[count];
        return true;
    }
};

class LayoutDecode {
public:
    LayoutDecode(void *file, size_t length, LayoutArena &arena)
        : file_(static_cast<u8 *>(file)), length_(length), arena_(arena) {}

    bool read(MenuLayoutData *&layout)
    {
        const u32 textureCount = word(8), textureTable = word(12);
        MenuTexture *textures;
        MenuPage **pages;
        int pageCount;
        if (!table(textureCount, textureTable, kTexture) || !arena_.take(layout) ||
            !arena_.take(textures, textureCount))
            return false;
        textureCount_ = textureCount;
        for (size_t i = 0; i < textureCount; ++i)
            if (!texture(textureTable + kTexture * i, textures ? textures + i : nullptr))
                return false;
        if (!list(0, pageCount, pages, [this](u32 off, MenuPage *&page) { return readPage(off, page); }))
            return false;
        if (layout)
            *layout = {pageCount, pages, static_cast<int>(textureCount), textures};
        return true;
    }

private:
    // The game targets are little-endian; memcpy also permits unaligned
    // scalar reads. Only borrowed UVs require native pointer alignment.
    u32 word(size_t off) const
    {
        u32 result;
        memcpy(&result, file_ + off, sizeof(result));
        return result;
    }

    bool fits(size_t off, size_t size) const
    {
        return off >= kHeader && off <= length_ && size <= length_ - off;
    }

    bool record(size_t off, size_t size) const
    {
        return !(off & 3) && fits(off, size);
    }

    const char *string(u32 off) const
    {
        return fits(off, 1) && memchr(file_ + off, '\0', length_ - off)
            ? reinterpret_cast<const char *>(file_ + off) : nullptr;
    }

    bool namedRecord(u32 off, size_t size) const
    {
        return record(off, size) && memchr(file_ + off, '\0', kName);
    }

    bool table(u32 count, u32 off, size_t stride) const
    {
        if (count == 0 && off == 0)
            return true;
        return count <= INT_MAX && count <= length_ / stride && record(off, count * stride);
    }

    template <class T, class Reader>
    bool list(size_t descriptor, int &count, T **&out, Reader readEntry)
    {
        const u32 n = word(descriptor), off = word(descriptor + 4);
        if (!table(n, off, sizeof(u32)) || !arena_.take(out, n))
            return false;
        count = static_cast<int>(n);
        for (size_t i = 0; i < n; ++i) {
            T *entry;
            if (!readEntry(word(off + sizeof(u32) * i), entry))
                return false;
            if (out)
                out[i] = entry;
        }
        return true;
    }

    bool readPage(u32 off, MenuPage *&page)
    {
        MenuLayoutItem **items;
        MenuLayer **layers;
        int itemCount, layerCount;
        if (!namedRecord(off, kPageLayer) || !arena_.take(page) ||
            !itemList(off + 0x40, itemCount, items, false) ||
            !list(off + 0x48, layerCount, layers, [this](u32 layerOff, MenuLayer *&layer) {
                return readLayer(layerOff, layer);
            }))
            return false;
        if (page) {
            memcpy(page->name, file_ + off, kName);
            page->itemCount = itemCount;
            page->items = items;
            page->layerCount = layerCount;
            page->layers = layers;
        }
        return true;
    }

    bool readLayer(u32 off, MenuLayer *&layer)
    {
        MenuLayoutItem **items, **objects;
        int itemCount, objectCount;
        if (!namedRecord(off, kPageLayer) || !arena_.take(layer) ||
            !itemList(off + 0x40, itemCount, items, false) ||
            !itemList(off + 0x48, objectCount, objects, true))
            return false;
        if (layer) {
            memcpy(layer->name, file_ + off, kName);
            layer->itemCount = itemCount;
            layer->items = items;
            layer->objectCount = objectCount;
            layer->objects = objects;
        }
        return true;
    }

    bool itemList(size_t descriptor, int &count, MenuLayoutItem **&items, bool objects)
    {
        return list(descriptor, count, items, [this, objects](u32 off, MenuLayoutItem *&item) {
            return itemChain(off, item, objects);
        });
    }

    bool itemChain(u32 off, MenuLayoutItem *&root, bool object)
    {
        // Each item has at most one outgoing active link. A power-of-two
        // checkpoint detects cycles (Brent) in one walk with no stack or map.
        u32 checkpoint = off;
        size_t span = 1, steps = 0;
        MenuLayoutItem **link = &root;
        for (;;) {
            u32 flags;
            MenuLayoutItem *item;
            if (!readItem(off, item, flags, object))
                return false;
            if (link)
                *link = item;
            if (!(flags & ITEM_HAS_ACTIVE))
                return true;
            off = word(off + 0x5c);
            if (off == checkpoint)
                return false;
            if (++steps == span) {
                checkpoint = off;
                span *= 2;
                steps = 0;
            }
            link = item ? &item->active : nullptr;
            object = false;
        }
    }

    bool readItem(u32 off, MenuLayoutItem *&item, u32 &flags, bool object)
    {
        if (!namedRecord(off, kItem) || !arena_.take(item))
            return false;
        flags = word(off + 0x40);
        MenuItemType *type = nullptr;
        MenuUV *uv = nullptr;
        MenuText *text = nullptr;
        const u8 *colors = nullptr;
        if ((flags & ITEM_TYPE_MASK) == ITEM_HAS_TYPE) {
            const u32 typeOff = word(off + 0x58);
            if (!record(typeOff, 4))
                return false;
            const char *name = string(word(typeOff));
            if (!name || !arena_.take(type))
                return false;
            if (type)
                type->name = name;
        } else if (object) {
            // PageLayout::createObject always reads a hook name.
            return false;
        }
        if (flags & ITEM_HAS_TEXTURE) {
            const u32 uvOff = word(off + 0x60);
            if (!record(uvOff, kUV) || word(uvOff) >= textureCount_)
                return false;
            uv = reinterpret_cast<MenuUV *>(file_ + uvOff);
        }
        if (flags & ITEM_HAS_COLORS) {
            const u32 colorOff = word(off + 0x64);
            if (!fits(colorOff, 16))
                return false;
            colors = file_ + colorOff;
        }
        if (flags & ITEM_HAS_TEXT) {
            if (!readText(word(off + 0x68), text))
                return false;
        }
        if (item) {
            memcpy(item, file_ + off, kItemPrefix);
            item->type = type;
            item->active = nullptr;
            item->uv = uv;
            item->colors = colors;
            item->text = text;
        }
        return true;
    }

    bool readText(u32 off, MenuText *&text)
    {
        if (!record(off, 0x10))
            return false;
        const char *value = string(word(off + 8));
        const u32 fontOff = word(off + 12);
        const char *font = string(fontOff);
        if (!value || (fontOff && !font) || !arena_.take(text))
            return false;
        if (text) {
            memcpy(text, file_ + off, kTextPrefix);
            text->text = value;
            text->font = font;
        }
        return true;
    }

    bool texture(size_t entry, MenuTexture *texture)
    {
        const u32 size = word(entry), off = word(entry + 4);
        if (!fits(off, 1))
            return false;
        u8 *const payload = file_ + off;
        void *data = payload;
        const bool gzip = fits(off, 2) && payload[0] == 0x1f && payload[1] == 0x8b;
        if (gzip) {
            // PMB keeps the unpacked size, not the length of the gzip
            // member. Keep the stream where it is; it is inflated on demand.
            if (!size || !fits(off, 18) || payload[2] != 8 || (payload[3] & 0xe0))
                return false;
        } else {
            if (!fits(off, size))
                return false;
            if (size >= 4 && word(off) == kTex1Magic) {
                const size_t end = size_t(off) + size;
                const size_t bytes = tex1_file_size(file_, end, off);
                void *meta;
                if (!bytes || !arena_.take(bytes, kTex1Align, meta))
                    return false;
                if (meta) {
                    data = tex1_file_build(meta, bytes, file_, end, off);
                    if (!data)
                        return false;
                }
            }
        }
        if (texture)
            *texture = {size, data};
        return true;
    }

    u8 *file_;
    size_t length_;
    LayoutArena &arena_;
    u32 textureCount_ = 0;
};

} // namespace

MenuLayoutData *decode_layout_file(void *bytes, size_t length, void *(*alloc)(size_t),
                                   void (*release)(void *))
{
    if (!bytes || length < kHeader || length > UINT32_MAX || !alloc || !release ||
        reinterpret_cast<uintptr_t>(bytes) % alignof(MenuUV))
        return nullptr;
    // The disk graph stores its records directly. Limit expansion to bound
    // work even if malformed tables repeatedly point at the same subgraph.
    constexpr size_t expansion = 8;
    static_assert(SIZE_MAX / expansion >= UINT32_MAX);
    MenuLayoutData *layout;
    LayoutArena measure{nullptr, length * expansion};
    if (!LayoutDecode(bytes, length, measure).read(layout))
        return nullptr;
    auto *storage = static_cast<u8 *>(alloc(measure.used));
    if (!storage)
        return nullptr;
    LayoutArena build{storage, measure.used};
    if (reinterpret_cast<uintptr_t>(storage) % kTex1Align ||
        !LayoutDecode(bytes, length, build).read(layout)) {
        release(storage);
        return nullptr;
    }
    return layout;
}
#endif

} /* namespace gt2k_menu */
