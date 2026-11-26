#pragma once

#include <GLES3/gl3.h>

// A native RGBA8 render target, optionally with a depth/stencil attachment.
// All methods, including destruction, run with the owning context current.
class GlesRenderTarget {
public:
    explicit GlesRenderTarget(bool depthStencil = true) : depthStencil_(depthStencil) {}
    ~GlesRenderTarget();
    GlesRenderTarget(const GlesRenderTarget &) = delete;
    GlesRenderTarget &operator=(const GlesRenderTarget &) = delete;

    // Preserves both attachments when the size is unchanged. New storage
    // has undefined contents; the frame executor must clear as needed.
    bool resize(GLsizei width, GLsizei height);
    void bind() const;

    // Blits an in-bounds source rectangle to a framebuffer (0 for the
    // Android surface). Coordinates have OpenGL's lower-left origin.
    struct Rect { GLint left, bottom, right, top; };
    void blit(GLuint destination, Rect source, Rect output, GLenum filter) const;

    GLuint colorTexture() const { return color_; }
    GLuint framebuffer() const { return framebuffer_; }
    GLsizei width() const { return width_; }
    GLsizei height() const { return height_; }

private:
    void release();
    bool depthStencil_;
    GLuint framebuffer_ = 0, color_ = 0, depth_ = 0;
    GLsizei width_ = 0, height_ = 0;
};
