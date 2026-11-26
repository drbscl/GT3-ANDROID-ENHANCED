#include "gles_render_target.h"

#include "platform/log.h"

#include <utility>

GlesRenderTarget::~GlesRenderTarget()
{
    release();
}

void GlesRenderTarget::release()
{
    if (framebuffer_)
        glDeleteFramebuffers(1, &framebuffer_);
    if (depth_)
        glDeleteTextures(1, &depth_);
    if (color_)
        glDeleteTextures(1, &color_);
    framebuffer_ = depth_ = color_ = attachedDepth_ = 0;
    width_ = height_ = 0;
}

bool GlesRenderTarget::resize(GLsizei width, GLsizei height)
{
    if (width <= 0 || height <= 0)
        return false;
    if (width == width_ && height == height_)
        return true;

    GLuint framebuffer = 0, color = 0, depth = 0;
    glGenFramebuffers(1, &framebuffer);
    if (format_ != Format::Depth)
        glGenTextures(1, &color);
    if (format_ != Format::Color)
        glGenTextures(1, &depth);
    if (framebuffer && (color || format_ == Format::Depth) && (depth || format_ == Format::Color)) {
        const auto alloc = [&](GLuint image, GLenum format) {
            glBindTexture(GL_TEXTURE_2D, image);
            glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        };
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        if (color) {
            alloc(color, GL_RGBA8);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
        } else {
            const GLenum none = GL_NONE;
            glDrawBuffers(1, &none);
            glReadBuffer(GL_NONE);
        }
        if (depth) {
            alloc(depth, GL_DEPTH_COMPONENT24);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
        }
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        const GLenum error = glGetError();
        if (status == GL_FRAMEBUFFER_COMPLETE && error == GL_NO_ERROR) {
            release();
            framebuffer_ = framebuffer;
            depth_ = attachedDepth_ = depth;
            color_ = color;
            width_ = width;
            height_ = height;
            return true;
        }
        pclog::write("GLES: cannot allocate %dx%d render target (framebuffer 0x%04X, GL 0x%04X)",
                     width, height, status, error);
    }
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &depth);
    glDeleteTextures(1, &color);
    return false;
}

void GlesRenderTarget::swap(GlesRenderTarget &other)
{
    std::swap(format_, other.format_);
    std::swap(framebuffer_, other.framebuffer_);
    std::swap(color_, other.color_);
    std::swap(depth_, other.depth_);
    std::swap(attachedDepth_, other.attachedDepth_);
    std::swap(width_, other.width_);
    std::swap(height_, other.height_);
}

void GlesRenderTarget::bind() const
{
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glViewport(0, 0, width_, height_);
}

void GlesRenderTarget::bind_depth(GLuint depth)
{
    bind();
    if (attachedDepth_ != depth) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
        attachedDepth_ = depth;
    }
}

void GlesRenderTarget::detach_shared_depth()
{
    if (attachedDepth_ != depth_)
        bind_depth(depth_);
}

void GlesRenderTarget::detach_depth(GLuint depth)
{
    if (depth && attachedDepth_ == depth)
        bind_depth(0);
}

void GlesRenderTarget::blit(GLuint destination, Rect source, Rect output, GLenum filter) const
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, destination);
    glBlitFramebuffer(source.left, source.bottom, source.right, source.top,
                      output.left, output.bottom, output.right, output.top,
                      format_ == Format::Depth ? GL_DEPTH_BUFFER_BIT : GL_COLOR_BUFFER_BIT, filter);
}
