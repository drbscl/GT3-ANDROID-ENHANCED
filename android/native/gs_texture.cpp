#include "gs_texture.h"

#include "platform/log.h"

#include <new>

GlesGsTexture::~GlesGsTexture()
{
    glDeleteTextures(1, &id_);
}

bool GlesGsTexture::upload(const gstex::TexSpace &space, const gstex::Tex0 &format,
                           const gstex::ClutBuffer *clut, const gstex::Texa &alpha,
                           GlesTextureStaging &staging)
{
    if (format.tw > 10 || format.th > 10 || !gstex::psm_valid(format.psm) ||
        (gstex::psm_indexed(format.psm) && (!clut || !clut->loaded())))
        return false;
    const GLsizei width = format.width(), height = format.height();
    const size_t pixels = static_cast<size_t>(width) * height;
    if (pixels > staging.capacity) {
        auto *data = new (std::nothrow) uint32_t[pixels];
        if (!data)
            return false;
        staging.data.reset(data);
        staging.capacity = pixels;
    }
    gstex::decode_tex0(space, format, clut, alpha, 0, 0, width, height, staging.data.get(), width);

    if (!id_) {
        glGenTextures(1, &id_);
        if (!id_)
            return false;
        glBindTexture(GL_TEXTURE_2D, id_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    } else {
        glBindTexture(GL_TEXTURE_2D, id_);
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    if (width == width_ && height == height_) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, staging.data.get());
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, staging.data.get());
    }
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        pclog::write("GLES: could not upload GS texture (%d x %d, GL 0x%04X)", width, height, error);
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}
