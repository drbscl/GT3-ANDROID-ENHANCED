#include "gles_render_target.h"

#include "platform/log.h"

GlesRenderTarget::~GlesRenderTarget()
{
    release();
}

void GlesRenderTarget::release()
{
    glDeleteFramebuffers(1, &framebuffer_);
    glDeleteRenderbuffers(1, &depth_);
    glDeleteTextures(1, &color_);
    framebuffer_ = depth_ = color_ = 0;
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
    glGenTextures(1, &color);
    if (depthStencil_)
        glGenRenderbuffers(1, &depth);
    if (framebuffer && color && (!depthStencil_ || depth)) {
        glBindTexture(GL_TEXTURE_2D, color);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (depth) {
            glBindRenderbuffer(GL_RENDERBUFFER, depth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
        if (depth)
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        const GLenum error = glGetError();
        if (status == GL_FRAMEBUFFER_COMPLETE && error == GL_NO_ERROR) {
            release();
            framebuffer_ = framebuffer;
            depth_ = depth;
            color_ = color;
            width_ = width;
            height_ = height;
            return true;
        }
        pclog::write("GLES: cannot allocate %dx%d render target (framebuffer 0x%04X, GL 0x%04X)",
                     width, height, status, error);
    }
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteRenderbuffers(1, &depth);
    glDeleteTextures(1, &color);
    return false;
}

void GlesRenderTarget::bind() const
{
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glViewport(0, 0, width_, height_);
}

void GlesRenderTarget::blit(GLuint destination, Rect source, Rect output, GLenum filter) const
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, destination);
    glBlitFramebuffer(source.left, source.bottom, source.right, source.top,
                      output.left, output.bottom, output.right, output.top, GL_COLOR_BUFFER_BIT, filter);
}
