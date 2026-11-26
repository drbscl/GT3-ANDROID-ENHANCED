#pragma once

#include <GLES3/gl3.h>

// Native color/depth storage. All methods, including destruction, run with
// the owning context current.
class GlesRenderTarget {
public:
    enum class Format { Color, ColorDepth, Depth };
    explicit GlesRenderTarget(bool depth = true) : format_(depth ? Format::ColorDepth : Format::Color) {}
    explicit GlesRenderTarget(Format format) : format_(format) {}
    ~GlesRenderTarget();
    GlesRenderTarget(const GlesRenderTarget &) = delete;
    GlesRenderTarget &operator=(const GlesRenderTarget &) = delete;

    // Preserves both attachments when the size is unchanged. New storage
    // has undefined contents; the frame executor must clear as needed.
    bool resize(GLsizei width, GLsizei height);
    void swap(GlesRenderTarget &other);
    void bind() const;
    void bind_depth(GLuint depth);
    void detach_shared_depth();
    void detach_depth(GLuint depth);

    // Blits an in-bounds source rectangle to a framebuffer (0 for the
    // Android surface). Coordinates have OpenGL's lower-left origin.
    struct Rect { GLint left, bottom, right, top; };
    void blit(GLuint destination, Rect source, Rect output, GLenum filter) const;

    Format format() const { return format_; }
    GLuint colorTexture() const { return color_; }
    GLuint depthTexture() const { return depth_; }
    GLuint framebuffer() const { return framebuffer_; }
    GLsizei width() const { return width_; }
    GLsizei height() const { return height_; }

private:
    void release();
    Format format_;
    GLuint framebuffer_ = 0, color_ = 0, depth_ = 0, attachedDepth_ = 0;
    GLsizei width_ = 0, height_ = 0;
};
