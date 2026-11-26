#pragma once

#include <GLES3/gl3.h>
#include "engine/pgl/native/gs_tex_format.h"
#include "engine/pgl/native/pgl_state_prim.h"
#include "engine/pgl/native/pgl_state_gs.h"

// Flat-colour or FST (fixed UV) GS sprite pairs. The caller owns depth,
// scissor and the framebuffer, and keeps this object's context current.
class GlesSprites {
public:
    GlesSprites() = default;
    ~GlesSprites();
    GlesSprites(const GlesSprites &) = delete;
    GlesSprites &operator=(const GlesSprites &) = delete;

    bool init();
    struct View {
        unsigned offsetX, offsetY;
        float gsWidth, gsHeight;    // GS dimensions of the GL viewport
        int pixelWidth, pixelHeight;
        uint8_t zPsm = 1;          // low nibble of GS ZBUF.PSM (default Z24)
        float designX = 1.0f, designY = 1.0f;
    };
    struct Texture {
        GLuint id;                // RGBA8 base-level image, full TEX0 dimensions
        gstex::Clamp clamp;
        unsigned function;       // TEX0.TFX
        bool useAlpha;            // TEX0.TCC
        bool fullColor;           // PRIM_FULL_COLOR
        bool linear;              // caller's base-level filter choice
    };
    struct Alpha {
        pgl::gs::AlphaGate gate = pgl::gs::AlphaGate::None;
        pgl::gs::Compare compare = pgl::gs::Compare::Always;
        uint8_t reference = 0;
        bool forceHighBit = false;
    };
    struct Blend {
        pgl::gs::Alpha equation;
        int left, bottom;
        bool opaqueDestination;
    };
    // Snapshot only the part of the current render target this sprite may
    // touch. Its old bytes are the GS destination inputs to the blend.
    void capture(int left, int bottom, int width, int height);
    void draw(const pgl::prim::GsVertex *pairs, GLsizei spriteCount, const View &view,
              const Texture *texture = nullptr, const Alpha *alpha = nullptr, const Blend *blend = nullptr);

    // Clip-space output of the VU1 primitive pipeline; ST is in texels.
    struct Vertex { float xyzw[4], st[2]; uint32_t rgba; };
    void load_triangles(const Vertex *vertices, GLsizei count);
    void draw_triangles(GLenum mode, GLint first, GLsizei count, bool gouraud, const Texture *texture,
                        const Alpha &alpha, const Blend *blend);

private:
    void fragment_state(const Texture *texture, const Alpha *alpha, const Blend *blend);
    GLuint program_ = 0;
    GLuint vao_ = 0, triangleVao_ = 0;
    GLuint buffer_ = 0;
    GLuint destination_ = 0;
    int destinationW_ = 0, destinationH_ = 0;
    GLint transform_ = -1;
    GLint designScale_ = -1;
    GLint pixelCenter_ = -1, textureMode_ = -1, clampU_ = -1, clampV_ = -1;
    GLint depthScale_ = -1, alphaTest_ = -1;
    GLint blendEquation_ = -1, blendFactor_ = -1, destinationOrigin_ = -1;
    GLint projected_ = -1, gouraud_ = -1;
};
