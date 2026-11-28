#pragma once

#include <GLES3/gl3.h>
#include "engine/pgl/native/pgl_commands.h"
#include "engine/pgl/native/gs_tex_decode.h"
#include "engine/pgl/native/pgl_state_prim.h"
#include "engine/pgl/native/pgl_state_gs.h"
#include "gles_render_target.h"

// GS sprite pairs and projected triangles. The caller owns depth, scissor
// and the framebuffer, and keeps this object's context current.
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
        int minFilter = -1;       // -1 uses the same filter for minification
        int sourceW = 0, sourceH = 0; // render target's logical size (zero for an uploaded TEX0)
        int texW = 0, texH = 0;        // full TEX0 size for target wrap modes
        unsigned psm = 0;
        gstex::Texa texa{};
        gstex::Rect replacement{}; // logical texel rectangle represented by the replacement image
        int anisotropy = 1;       // Shader tap limit; only eligible 3D color textures set this.
    };
    struct Alpha {
        pgl::gs::AlphaGate gate = pgl::gs::AlphaGate::None;
        pgl::gs::Compare compare = pgl::gs::Compare::Always;
        uint8_t reference = 0;
        bool forceHighBit = false;
        bool frame16 = false;
        unsigned scanmask = 0;
        float rowScale = 0, targetHeight = 0;
    };
    struct Blend {
        pgl::gs::Alpha equation;
        int left, bottom;
        bool opaqueDestination;
        bool enabled = true;
        int date = -1;
        uint32_t fbmask = 0;
        bool pabe = false;
    };
    bool framebuffer_fetch() const { return framebufferFetch_; }
    // Snapshot only the part of the framebuffer touched by this primitive.
    // The GS reads its old bytes for blending, DATE, and per-bit write masks.
    void capture(int left, int bottom, int width, int height);
    void draw(const pgl::prim::GsVertex *pairs, GLsizei spriteCount, const View &view,
              const Texture *texture = nullptr, const Alpha *alpha = nullptr, const Blend *blend = nullptr);

    // Clip-space output of the VU1 primitive pipeline; ST is in texels.
    struct Vertex { float xyzw[4], st[2]; uint32_t rgba; float fog = 255, hide = 0; };
    void load_triangles(const Vertex *vertices, GLsizei count, const uint32_t *indices = nullptr,
                        GLsizei indexCount = 0);
    struct FlareSample { GLuint texture = 0; GLint x = 0, y = 0; };
    void draw_triangles(GLenum mode, GLint first, GLsizei count, bool gouraud, const Texture *texture,
                        const Alpha &alpha, const Blend *blend, bool indexed = false,
                        const pgl::gs::FogCol *fog = nullptr, const FlareSample *flare = nullptr);

    bool color_correct(GLuint source, int width, int height, const pglr::CmdPfxColor &cmd);
    bool antialias(GLuint source);
    bool flare_result(GLuint source, const PglrFlareQuery &query, int sourceHeight, const float *wx, const float *wy);
    enum class ColorFilter { Point, Linear, Area };
    bool copy_color(GLuint source, int sourceW, int sourceH, GlesRenderTarget::Rect input,
                    GlesRenderTarget::Rect output, ColorFilter filter);

private:
    struct Program {
        GLuint id = 0;
        GLint transform, designScale, pixelCenter, depthScale;
        GLint textureMode, clampU, clampV, targetShape, targetFormat, replacementRegion;
        GLint alphaTest, frame16, scanmask;
        GLint blendEquation, blendFactor, destinationOrigin, destinationTest, destinationMask;
        GLint projected, gouraud, fogColor, flarePixel;
        bool flareActive = false;
    };
    static void init_program(Program &p, GLuint id);
    Program &use_program(const Blend *blend);
    bool begin_effect(GLuint source, int effect);
    static void fragment_state(const Program &p, const Texture *texture, const Alpha *alpha, const Blend *blend);
    Program plain_{}, destinationRead_{};
    GLuint vao_ = 0, triangleVao_ = 0;
    GLuint buffer_ = 0, indexBuffer_ = 0;
    GLuint destination_ = 0;
    int destinationW_ = 0, destinationH_ = 0;
    bool framebufferFetch_ = false;
    GLuint effect_ = 0, curve_ = 0;
    GLint effectMode_ = -1, effectSize_ = -1, effectMatrix_ = -1, effectBox_ = -1, effectFlare_ = -1;
    GLint effectOrigin_ = -1;
    GLint effectWeightsX_ = -1, effectWeightsY_ = -1;
};
