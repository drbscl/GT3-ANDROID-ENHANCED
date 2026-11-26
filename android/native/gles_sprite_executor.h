#pragma once

#include <optional>
#include <unordered_map>
#include <vector>

#include "engine/pgl/native/pgl_commands.h"
#include "engine/pgl/native/vif_model.h"
#include "gles_render_target.h"
#include "gles_sprites.h"
#include "gs_texture.h"

// Executes GS command lists on a current GLES context. Returns false on an
// unsupported command/state; the caller must not present that frame.
class GlesSpriteExecutor {
public:
    using Sublists = std::unordered_map<const void *, pglr::CmdList>;
    // Android's CMD_TEX_SOURCE payload, followed by transferCount CmdUploads.
    struct TexSource {
        uint64_t tex0;
        uint32_t firstBlock, blocks, transferCount;
    };
    bool submit(const pglr::CmdList &list, const Sublists *sublists = nullptr);
    bool upload(const pglr::CmdUpload &image);
    void model_written(const void *model);
    void model_loaded(const void *model);
    void modelset_loaded(const void *const *packets, int count);
    bool blit(uint32_t frameBlock, GLuint destination, GlesRenderTarget::Rect source,
              GlesRenderTarget::Rect output, GLenum filter) const;
    bool blit_display(uint32_t frameBlock, uint32_t psm, int x, int y, int w, int h,
                      GlesRenderTarget::Rect output) const;

private:
    struct Frame {
        int width = 0, height = 0; // GS dimensions, before native scaling
        float dx = 1.0f, dy = 1.0f;
        uint32_t psm = 0;
        bool declared = false;
        bool needsClear = true;
        GlesRenderTarget target{false};
    };
    struct Depth {
        GlesRenderTarget target{GlesRenderTarget::Format::Depth};
        int width = 0, height = 0;
        uint32_t psm = 0;
    };
    struct Texture {
        GlesGsTexture res;
        uint64_t format = 0, alpha = 0;
        uint64_t upload = 0;
        uint64_t palette = 0;
    };
    struct ModelPart {
        const void *data = nullptr;
        uint16_t qwc = 0, tex = 0;
        uint8_t mode = 0;
        bool decoded = false;
        gt3vif::Mesh mesh;
    };
    struct Model {
        uint64_t used = 0;
        unsigned overlay = 0;
        std::vector<ModelPart> parts;
        bool registeredSet = false;
    };

    bool execute(const pglr::CmdList &list, const Sublists *sublists, unsigned depth);
    bool command(pglr::CmdType type, const void *payload);
    bool define_target(const pglr::CmdTarget &target);
    bool readback(const pglr::CmdReadback &read);
    bool half_blend(const pglr::CmdHalfBlend &cmd);
    bool color_correct(const pglr::CmdPfxColor &cmd);
    bool split_planes(const pglr::CmdPfxSplit &cmd);
    bool post_aa(const pglr::CmdPostAa &cmd);
    bool flare_query(const PglrFlareQuery &query);
    bool gpu_section(int id);
    bool snapshot(Frame &frame);
    static bool prepare(Frame &frame);
    Depth *depth(uint32_t block, uint32_t psm, int width, int height, int nativeW, int nativeH);
    bool copy_depth(Frame &frame, uint32_t block, const pgl::gs::DrawState &state, const pgl::gs::Regs &regs,
                    const pgl::prim::GsVertex *vertices, int count);
    bool draw(const pglr::CmdPrim &prim);
    void project_immediate(const pgl::prim::GsVertex *vertices, int count, pgl::gs::PrimType type,
                           const GlesSprites::View &view);
    struct ModelBatch {
        const pglr::CmdModel &command;
        const gt3vif::Mesh &mesh;
        const gt3vif::Batch &batch;
        unsigned overlay;
        float flare;
    };
    bool draw(uint32_t bits, const pgl::prim::GsVertex *vertices, int count,
              const pglr::CmdStrip *strip = nullptr, const pglr::CmdTri16 *tri16 = nullptr,
              const ModelBatch *model = nullptr);
    bool draw_strip(const pglr::CmdStrip &strip);
    bool draw_tri16(const pglr::CmdTri16 &tri16);
    bool draw_model(const pglr::CmdModel &cmd);
    bool gif(const pglr::CmdGif &cmd);
    bool gif_write(unsigned reg, uint64_t value);
    bool gif_packed(unsigned reg, const uint8_t *word);
    bool gif_vertex(uint16_t x, uint16_t y, uint32_t z, bool kick);
    bool flush_gif();
    bool transfer_image(const uint8_t *bytes, size_t length);
    bool write_ad(uint32_t address, uint64_t value);
    void set_register(unsigned context, unsigned reg, uint64_t value);
    void flush(const pglr::CmdRegs &regs);
    bool texture_source(const TexSource &source);
    GLuint texture(const gstex::Tex0 &format, uint64_t texa, uint64_t texclut);
    bool uses_source(uint64_t tex0) const;

    pgl::gs::Regs contexts_[2]{};
    pgl::prim::GsVertex gifVertex_{};
    pgl::prim::GsVertex gifFirst_{};
    std::vector<pgl::prim::GsVertex> gifSprites_;
    uint32_t gifPrim_ = 0;
    bool gifHalfPair_ = false;
    uint64_t bitbltbuf_ = 0, trxpos_ = 0, trxreg_ = 0;
    pglr::CmdUpload transfer_{};
    size_t transferBytes_ = 0;
    std::vector<uint8_t> transferData_;
    int clutBase_[2] = {-1, -1};
    std::unordered_map<uint32_t, Frame> targets_;
    std::unordered_map<uint32_t, Depth> depths_;
    Texture texture_;
    gstex::TexSpace vram_;
    gstex::TexSpace sourceVram_;
    GlesGsTexture sourceTexture_;
    uint64_t sourceKey_ = 0, sourceAlpha_ = 0, sourceClut_ = 0;
    bool sourceActive_ = false, sourceReady_ = false;
    gstex::ClutBuffer clut_;
    GlesTextureStaging staging_;
    GlesSprites sprites_;
    GlesRenderTarget readbackTarget_{false};
    GlesRenderTarget feedback_{false};
    GlesRenderTarget depthFeedback_{GlesRenderTarget::Format::Depth};
    std::vector<uint32_t> framePixels_;
    std::vector<uint8_t> planePixels_;
    GlesRenderTarget halfSnapshot_{false};
    std::optional<uint32_t> halfBlock_;
    std::vector<GlesSprites::Vertex> projected_;
    std::vector<uint32_t> immediateIndices_;
    std::unordered_map<const void *, Model> models_;
    gt3vif::Mesh transientModel_;
    uint64_t submission_ = 0;
    float designX_ = 1.0f, designY_ = 1.0f;
    float lineWidth_ = 1.0f;
    uint64_t uploadGeneration_ = 1;
    uint64_t paletteGeneration_ = 1;
    bool sectionOpen_ = false;
};
