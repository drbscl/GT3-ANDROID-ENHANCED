#pragma once

#include <GLES3/gl3.h>
#include <array>
#include <cstddef>
#include <vector>

#include "engine/pgl/native/pgl_commands.h"
#include "engine/pgl/native/gs_tex_decode.h"
#include "engine/pgl/native/pgl_state_prim.h"
#include "engine/pgl/native/pgl_state_gs.h"
#include "engine/pgl/native/vif_model.h"
#include "gles_render_target.h"

// GS sprite pairs and projected triangles. The caller owns depth, scissor
// and the framebuffer, and keeps this object's context current.
// Program and vertex array bindings are owned by this renderer.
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

    // Keep the handle in the decoded mesh cache, with a lifetime shorter than
    // this renderer's. Reset only retires the allocation; it needn't have GL current.
    class ModelGeometry {
    public:
        ModelGeometry() = default;
        ~ModelGeometry();
        ModelGeometry(ModelGeometry &&other) noexcept;
        ModelGeometry &operator=(ModelGeometry &&other) noexcept;
        ModelGeometry(const ModelGeometry &) = delete;
        ModelGeometry &operator=(const ModelGeometry &) = delete;
        explicit operator bool() const { return owner_ != nullptr; }
        void reset() noexcept;

    private:
        friend class GlesSprites;
        GlesSprites *owner_ = nullptr;
        std::size_t slot_ = 0;
    };
    // The executor's decoder already rotates to GLES's last provoking vertex.
    // Rebase its batch-relative indices without changing that winding or order.
    bool load_model_geometry(ModelGeometry &geometry, const gt3vif::Mesh &mesh);
    enum class ModelLight { Unlit, Diffuse, Spec2, Spec4, Constant, Local, EnvSphere, EnvPanorama };
    struct ModelDraw {
        const ModelGeometry &geometry;
        const PglrVu1 &vu;
        const PglrModelPart &part;
        const View &view;
        ModelLight light;
        int exponent; // 4, 8 or 16 for Spec2, Spec4 and Local
        gt3vif::VertexFormat format; // modeFormat of the uploaded mesh
        float texW = 1, texH = 1, overlay = 0;
    };
    struct FlareSample { GLuint texture = 0; GLint x = 0, y = 0; };
    // With a model, first is relative to the mesh's index span, not the batch.
    void draw_triangles(GLenum mode, GLint first, GLsizei count, bool gouraud, const Texture *texture,
                        const Alpha &alpha, const Blend *blend, bool indexed = false,
                        const pgl::gs::FogCol *fog = nullptr, const FlareSample *flare = nullptr,
                        const ModelDraw *model = nullptr);

    bool color_correct(GLuint source, int width, int height, const pglr::CmdPfxColor &cmd);
    bool antialias(GLuint source);
    bool flare_result(GLuint source, const PglrFlareQuery &query, int sourceHeight, const float *wx, const float *wy);
    enum class ColorFilter { Point, Linear, Area };
    bool copy_color(GLuint source, int sourceW, int sourceH, GlesRenderTarget::Rect input,
                    GlesRenderTarget::Rect output, ColorFilter filter);

private:
    // Program uniforms persist across binds. New linked programs start with
    // zeroes, so identical GS state needs no driver call.
    template<class T, std::size_t N> struct Uniform {
        GLint location = -1;
        std::array<T, N> value{};

        template<auto Upload, class... Args> void set(Args... args)
        {
            const std::array<T, N> next{static_cast<T>(args)...};
            if (location >= 0 && value != next) {
                value = next;
                Upload(location, static_cast<T>(args)...);
            }
        }
    };
    struct Program {
        GLuint id = 0;
        GLint transform, designScale, pixelCenter, depthScale;
        Uniform<GLint, 4> textureMode, targetShape, targetFormat, replacementRegion, alphaTest;
        Uniform<GLint, 3> clampU, clampV, blendEquation, blendFactor;
        Uniform<GLint, 2> destinationOrigin, destinationTest;
        Uniform<GLint, 1> frame16, projected, gouraud;
        Uniform<GLuint, 1> destinationMask;
        Uniform<GLfloat, 3> scanmask;
        Uniform<GLfloat, 4> fogColor;
        GLint flarePixel;
        bool flareActive = false;
    };
    struct ModelProgram {
        Program pipe;
        GLint matrix, params, lighting;
        Uniform<GLint, 4> mode;
        float matrixValue[16]{}, paramsValue[24]{}, lightingValue[64]{};
    };
    static constexpr std::size_t kModelPageBytes = 4 * 1024 * 1024;
    static constexpr std::size_t kMaxResidentModelBytes = 64 * 1024 * 1024;
    struct ModelRange {
        std::size_t begin, end;
    };
    struct ModelPage {
        GLuint vao = 0, buffer = 0;
        std::size_t capacity = 0, live = 0;
        std::vector<ModelRange> free; // sorted, disjoint and coalesced
        void recycle(ModelRange range);
    };
    struct ModelAllocation {
        ModelRange range;
        std::size_t page, indexOffset, next = 0;
    };
    bool init_model_programs();
    void init_model_program(ModelProgram &p, GLuint id);
    ModelProgram &use_model_program(const Texture *texture, const Alpha &alpha,
                                    const Blend *blend, const ModelDraw &model);
    static void model_state(ModelProgram &p, const ModelDraw &model, bool fog);
    bool init_model_page(ModelPage &page, std::size_t bytes);
    void release_model_page(ModelPage &page);
    void retire_model_geometry(std::size_t slot);
    void release_retired_models();
    void init_program(Program &p, GLuint id);
    void bind_program(GLuint id);
    void bind_vertex_array(GLuint id);
    Program &use_program(const Blend *blend);
    bool begin_effect(GLuint source, int effect);
    static void fragment_state(Program &p, const Texture *texture, const Alpha *alpha, const Blend *blend);
    Program plain_{}, destinationRead_{};
    ModelProgram modelPlain_{}, modelDestinationRead_{}, modelFetchNoDiscard_{};
    ModelProgram modelUploaded_[2][2]{}; // coherent fetch, no discard
    bool modelProgramAttempted_ = false;
    bool modelFetchNoDiscardAttempted_ = false;
    bool modelUploadedAttempted_[2][2]{};
    std::array<ModelPage, kMaxResidentModelBytes / kModelPageBytes> modelPages_{};
    std::vector<ModelAllocation> modelAllocations_;
    std::vector<uint32_t> modelIndices_;
    std::size_t retiredModelAllocations_ = 0, freeModelAllocations_ = 0;
    std::size_t modelPageBytes_ = 0; // includes unused space and alignment padding
    GLuint vao_ = 0, triangleVao_ = 0;
    GLuint activeProgram_ = 0, activeVao_ = 0;
    GLuint buffer_ = 0, indexBuffer_ = 0;
    GLuint destination_ = 0;
    int destinationW_ = 0, destinationH_ = 0;
    bool framebufferFetch_ = false;
    GLuint effect_ = 0, curve_ = 0;
    GLint effectMode_ = -1, effectSize_ = -1, effectMatrix_ = -1, effectBox_ = -1, effectFlare_ = -1;
    GLint effectOrigin_ = -1;
    GLint effectWeightsX_ = -1, effectWeightsY_ = -1;
};
