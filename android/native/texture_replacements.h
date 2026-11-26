#pragma once

#include <GLES3/gl3.h>
#include <array>
#include <memory>
#include <optional>

#include "engine/pgl/native/gs_tex_decode.h"

namespace pglr { struct CmdUpload; }

namespace android_textures {

// Every CLUT block belonging to a Tex1 set, including its color variations.
struct PaletteBlocks {
    std::array<uint32_t, gstex::GS_MEM_BLOCKS / 32> bits{};
    void add(uint32_t psm, uint32_t cpsm, uint32_t cbp, uint32_t csa);
    bool contains(uint32_t block) const;
};

// Frozen PC Enhanced hash over post-palette 0xAABBGGRR words (GS alpha).
uint64_t content_hash(const uint32_t *pixels, uint32_t w, uint32_t h);
bool enabled();

class Replacements {
public:
    Replacements();
    ~Replacements();
    Replacements(const Replacements &) = delete;
    Replacements &operator=(const Replacements &) = delete;

    // Record just the affected blocks after a successful upload, so that unrelated
    // GS writes (including CT24's preserved top byte) never become pack textures.
    void transfer(const pglr::CmdUpload &upload);
    void group(uintptr_t id, uint32_t base, const PaletteBlocks &palette,
               const pglr::CmdUpload *uploads, uint32_t count);
    const PaletteBlocks *owner(const gstex::Tex0 &format) const;
    void begin_frame(); // current GL context
    std::optional<uint64_t> observe(const gstex::Tex0 &format, const gstex::Rect &region,
                                    const uint32_t *pixels, const PaletteBlocks &palette,
                                    bool isolatedSource, uint32_t emptyPixel);
    GLuint lookup(uint64_t hash);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace android_textures
