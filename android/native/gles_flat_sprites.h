#pragma once

#include <GLES3/gl3.h>
#include "engine/pgl/native/pgl_state_prim.h"

// Opaque, flat GS sprite pairs. The caller owns the framebuffer, viewport,
// scissor and pass state, and keeps the GLES context current for this object.
class GlesFlatSprites {
public:
    GlesFlatSprites() = default;
    ~GlesFlatSprites();
    GlesFlatSprites(const GlesFlatSprites &) = delete;
    GlesFlatSprites &operator=(const GlesFlatSprites &) = delete;

    bool init();
    void draw(const pgl::prim::GsVertex *pairs, GLsizei spriteCount,
              unsigned offsetX, unsigned offsetY, float gsWidth, float gsHeight);

private:
    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLuint buffer_ = 0;
    GLint transform_ = -1;
};
