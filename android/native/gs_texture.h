#pragma once

#include <GLES3/gl3.h>
#include <memory>

#include "engine/pgl/native/gs_tex_decode.h"

// The render thread can reuse the same staging memory for all GS textures.
struct GlesTextureStaging {
    std::unique_ptr<uint32_t[]> data;
    size_t capacity = 0;
};

// A complete, base-level GS texture with byte-exact GS alpha.
class GlesGsTexture {
public:
    GlesGsTexture() = default;
    ~GlesGsTexture();
    GlesGsTexture(const GlesGsTexture &) = delete;
    GlesGsTexture &operator=(const GlesGsTexture &) = delete;

    bool upload(const gstex::TexSpace &space, const gstex::Tex0 &format,
                const gstex::ClutBuffer *clut, const gstex::Texa &alpha, GlesTextureStaging &staging);
    GLuint id() const { return id_; }

private:
    GLuint id_ = 0;
    GLsizei width_ = 0, height_ = 0;
};
