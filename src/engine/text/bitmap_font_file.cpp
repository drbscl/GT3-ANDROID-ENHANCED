#include "engine/text/bitmap_font_file.h"

#include "engine/pgl/G001_flare.h"
#include "engine/pgl/native/gs_tex1.h"

#include <cstring>
#include <new>
#include <vector>

namespace {
struct Header {
    uint32_t magic, self, extra, unused;
    uint16_t count, flags;
    uint32_t fonts, textures;
};
struct Face {
    uint32_t name, glyphs;
    uint16_t first, last;
    uint8_t width, lineHeight;
    int8_t ascent;
    uint8_t kernRows, kanjiW, kanjiH;
    int8_t kanjiX, kanjiY;
    uint8_t extra[8];
    uint32_t texture;
};
struct Glyph {
    int8_t bearingX, bearingY;
    uint8_t w, h, advance, u;
    uint16_t v;
    uint32_t left, right;
};
static_assert(sizeof(Header) == 0x1c && sizeof(Face) == 0x20 && sizeof(Glyph) == 0x10);
struct Storage {
    FontSet file;
    void *original;
};
struct FaceData {
    Face face;
    gstex::Tex1Set texture;
    size_t glyphCount;
};

bool range(size_t len, uint32_t offset, size_t bytes)
{
    return offset >= sizeof(Header) && offset <= len && bytes <= len - offset;
}

template<class T> T read(const uint8_t *p)
{
    T value;
    std::memcpy(&value, p, sizeof(T));
    return value;
}

// All records are carved from the same suitably aligned game heap block.
template<class T> size_t reserve(size_t &total, size_t count)
{
    const auto at = (total + alignof(T) - 1) & ~(alignof(T) - 1);
    total = at + count * sizeof(T);
    return at;
}
}

FontSet *bitmap_font_decode(void *bytes, size_t length, void *(*alloc)(size_t))
{
    if (!bytes || length < sizeof(Header))
        return nullptr;
    auto *raw = static_cast<uint8_t *>(bytes);
    const auto h = read<Header>(raw);
    if (h.magic != 0x31305446 || h.self || !h.count ||
        !range(length, h.fonts, size_t(h.count) * 4) || !range(length, h.textures, size_t(h.count) * 4) ||
        (h.extra && !range(length, h.extra, 1)))
        return nullptr;

    std::vector<FaceData> faces;
    faces.reserve(h.count);
    size_t nativeBytes = sizeof(Storage);
    reserve<PglFont *>(nativeBytes, h.count);
    reserve<Tex1Image *>(nativeBytes, h.count);
    for (unsigned i = 0; i < h.count; ++i) {
        const uint32_t f = read<uint32_t>(raw + h.fonts + 4 * i);
        const uint32_t t = read<uint32_t>(raw + h.textures + 4 * i);
        if (!range(length, f, sizeof(Face)) || !range(length, t, 0x30))
            return nullptr;
        auto &entry = faces.emplace_back();
        entry.face = read<Face>(raw + f);
        const auto &d = entry.face;
        if (d.first > d.last || !range(length, d.name, 1) || !std::memchr(raw + d.name, '\0', length - d.name))
            return nullptr;
        entry.glyphCount = d.glyphs ? size_t(d.last - d.first) + 1 : 0;
        if (entry.glyphCount && !range(length, d.glyphs, entry.glyphCount * sizeof(Glyph)))
            return nullptr;
        for (size_t j = 0; j < entry.glyphCount; ++j) {
            const auto g = read<Glyph>(raw + d.glyphs + j * sizeof(Glyph));
            if ((g.left && !range(length, g.left, d.kernRows)) || (g.right && !range(length, g.right, d.kernRows)))
                return nullptr;
        }
        // Bitmap faces use static palettes. Other Tex1 owners handle anims and variations.
        if (read<uint32_t>(raw + t + 0x20) || read<uint32_t>(raw + t + 0x24) ||
            !gstex::tex1_parse(raw, length, t, entry.texture) || entry.texture.tex.empty())
            return nullptr;
        for (const auto &u : entry.texture.uploads)
            if (!u.data || u.bytes != gstex::image_bytes(u.t.dpsm, u.t.w, u.t.h))
                return nullptr;
        reserve<PglFont>(nativeBytes, 1);
        reserve<Tex1Image>(nativeBytes, 1);
        reserve<FontGlyph>(nativeBytes, entry.glyphCount);
        reserve<GsTexRegs>(nativeBytes, entry.texture.tex.size());
        reserve<Tex1Xfer>(nativeBytes, entry.texture.uploads.size());
        if (nativeBytes > 64u << 20)
            return nullptr;
    }

    auto *memory = static_cast<uint8_t *>(alloc(nativeBytes));
    if (!memory)
        return nullptr;
    auto *storage = new (memory) Storage{};
    storage->original = bytes;
    auto &set = storage->file;
    size_t used = sizeof(Storage);
    set.magic = h.magic;
    set.self = &set;
    set.unk_08 = h.extra ? raw + h.extra : nullptr;
    set.unk_0C = h.unused;
    set.unk_12 = h.flags;
    set.count = h.count;
    set.fonts = reinterpret_cast<PglFont **>(memory + reserve<PglFont *>(used, h.count));
    set.tex = reinterpret_cast<Tex1Image **>(memory + reserve<Tex1Image *>(used, h.count));
    for (unsigned i = 0; i < h.count; ++i) {
        const auto &entry = faces[i];
        const auto &d = entry.face;
        const auto &tex = entry.texture;
        auto *f = new (memory + reserve<PglFont>(used, 1)) PglFont{};
        auto *t = new (memory + reserve<Tex1Image>(used, 1)) Tex1Image{};
        auto *glyphs = reinterpret_cast<FontGlyph *>(memory + reserve<FontGlyph>(used, entry.glyphCount));
        auto *regs = reinterpret_cast<GsTexRegs *>(memory + reserve<GsTexRegs>(used, tex.tex.size()));
        auto *xfer = reinterpret_cast<Tex1Xfer *>(memory + reserve<Tex1Xfer>(used, tex.uploads.size()));
        *f = {reinterpret_cast<const char *>(raw + d.name), entry.glyphCount ? glyphs : nullptr,
              d.first, d.last, d.width, d.lineHeight, d.ascent, d.kernRows, d.kanjiW, d.kanjiH, d.kanjiX, d.kanjiY, {}, t};
        std::memcpy(f->unk_14, d.extra, sizeof(d.extra));
        set.fonts[i] = f;
        set.tex[i] = t;
        for (size_t j = 0; j < entry.glyphCount; ++j) {
            const auto g = read<Glyph>(raw + d.glyphs + j * sizeof(Glyph));
            new (glyphs + j) FontGlyph{g.bearingX, g.bearingY, g.w, g.h, g.advance, g.u, g.v,
                g.left ? reinterpret_cast<const s8 *>(raw + g.left) : nullptr,
                g.right ? reinterpret_cast<const s8 *>(raw + g.right) : nullptr};
        }
        t->magic = 0x31786554;
        t->self = t;
        t->size = tex.size;
        t->vramBase = tex.vramBase;
        t->vramSize = tex.vramSize;
        t->nTex = tex.tex.size();
        t->nXfer = tex.uploads.size();
        t->tex = regs;
        t->xfer = t->nXfer ? xfer : nullptr;
        for (size_t j = 0; j < tex.tex.size(); ++j) {
            const auto &r = tex.tex[j];
            new (regs + j) GsTexRegs{r.tex0, r.tex1, r.miptbp1, r.miptbp2, r.clamp};
        }
        for (size_t j = 0; j < tex.uploads.size(); ++j) {
            const auto &u = tex.uploads[j];
            new (xfer + j) Tex1Xfer{const_cast<uint8_t *>(u.data), static_cast<u16>(u.t.dbp), static_cast<u8>(u.t.dbw),
                                  static_cast<u8>(u.t.dpsm), static_cast<u16>(u.t.w), static_cast<u16>(u.t.h)};
        }
    }
    return &set;
}

void bitmap_font_release(FontSet *file, void (*free_block)(void *))
{
    if (file) {
        auto *storage = reinterpret_cast<Storage *>(file);
        free_block(storage->original);
        free_block(storage);
    }
}
