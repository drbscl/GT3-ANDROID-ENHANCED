#pragma once

#include <unordered_map>

#include "engine/pgl/native/pgl_commands.h"
#include "gles_render_target.h"
#include "gles_sprites.h"
#include "gs_texture.h"

// Executes GS sprite command lists on a current GLES context. Returns false
// on an unsupported command/state; the caller must not present that frame.
// It does not yet implement model/GIF execution, target feedback, shared depth
// buffers or general GS blending. GS state persists between submissions.
class GlesSpriteExecutor {
public:
    bool submit(const pglr::CmdList &list);
    bool blit(uint32_t frameBlock, GLuint destination, GlesRenderTarget::Rect source,
              GlesRenderTarget::Rect output, GLenum filter) const;

private:
    struct Frame {
        int width = 0, height = 0; // GS dimensions, before native scaling
        float dx = 1.0f, dy = 1.0f;
        uint32_t psm = 0;
        bool declared = false;
        bool needsClear = true;
        GlesRenderTarget target;
        int zBuffer = -1;
    };
    struct Texture {
        GlesGsTexture res;
        uint64_t format = 0, alpha = 0;
        uint64_t upload = 0;
        uint64_t palette = 0;
    };

    bool command(pglr::CmdType type, const void *payload);
    bool define_target(const pglr::CmdTarget &target);
    static bool prepare(Frame &frame);
    bool draw(const pglr::CmdPrim &prim);
    bool write_ad(uint32_t address, uint64_t value);
    void set_register(unsigned context, unsigned reg, uint64_t value);
    void flush(const pglr::CmdRegs &regs);
    bool upload(const pglr::CmdUpload &image);
    GLuint texture(const gstex::Tex0 &format, uint64_t texa);

    pgl::gs::Regs contexts_[2]{};
    int clutBase_[2] = {-1, -1};
    std::unordered_map<uint32_t, Frame> targets_;
    Texture texture_;
    gstex::TexSpace vram_;
    gstex::ClutBuffer clut_;
    GlesTextureStaging staging_;
    GlesSprites sprites_;
    uint64_t uploadGeneration_ = 1;
    uint64_t paletteGeneration_ = 1;
};
