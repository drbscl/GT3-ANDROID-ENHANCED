#pragma once

#include <array>
#include <list>
#include <optional>
#include <unordered_map>
#include <memory>
#include <vector>

#include "engine/pgl/native/pgl_commands.h"
#include "engine/pgl/native/vif_model.h"
#include "gles_render_target.h"
#include "gles_sprites.h"
#include "gs_texture.h"
#include "gs_texture_epochs.h"
#include "texture_replacements.h"

// Executes GS command lists on a current GLES context. Returns false on an
// unsupported command/state; the caller must not present that frame.
class GlesSpriteExecutor {
public:
    using Sublists = std::unordered_map<const void *, pglr::CmdList>;
    // Android Tex1 payload: transferCount CmdUploads followed by the optional CLUT block mask.
    struct TexSource {
        uint64_t tex0;
        uintptr_t identity;
        uint32_t firstBlock, blocks, transferCount;
        bool masked;
        const pglr::CmdUpload *uploads() const
        {
            return reinterpret_cast<const pglr::CmdUpload *>(this + 1);
        }
        const android_textures::PaletteBlocks *palette() const
        {
            return masked ? reinterpret_cast<const android_textures::PaletteBlocks *>(uploads() + transferCount)
                          : nullptr;
        }
    };
    bool submit(const pglr::CmdList &list, const Sublists *sublists, int pictureW, int pictureH, int renderScale);
    bool upload(const pglr::CmdUpload &image);
    bool upload_tex1(const TexSource &source);
    void model_written(const void *model);
    void model_loaded(const void *model);
    void modelset_loaded(const void *const *packets, int count);
    bool blit_display(uint32_t frameBlock, uint32_t psm, int x, int y, int w, int h,
                      GlesRenderTarget::Rect output, GlesRenderTarget::Rect &source);

private:
    struct Extent { int width = 0, height = 0; };
    struct Frame {
        int width = 0, height = 0; // GS dimensions, before native scaling
        float dx = 1.0f, dy = 1.0f;
        uint64_t scaleGeneration = 0;
        uint32_t psm = 0;
        bool declared = false;
        bool needsClear = true;
        bool sizeDirty = true;
        bool gsResolution = false; // This buffer holds discrete GS pixels, not a picture.
        bool envNative = false;
        GlesRenderTarget target{false};
    };
    struct EnvTarget {
        uint64_t lastRead = 0;
        int width = 0, height = 0;
        uint32_t psm = 0;
    };
    struct Depth {
        GlesRenderTarget target{GlesRenderTarget::Format::Depth};
        int width = 0, height = 0;
        uint32_t psm = 0;
    };
    struct Texture {
        GlesGsTexture res;
        uint64_t alpha = 0;
        uint64_t checkedUpload = 0, content = 0, checkedPalette = 0;
        uint32_t paletteFormat = 0;
        GsTextureEpochs::Coverage coverage;
        std::unique_ptr<uint8_t[]> rawTexels;
        size_t rawBytes = 0;
        Texture *rawNewer = nullptr, *rawOlder = nullptr;
        gstex::ClutBuffer::RawPalette palette;
        size_t bytes = 0;
        bool valid = false;
        bool observed = false;
        gstex::Rect region{};
        std::optional<uint64_t> hash;
    };
    void mark_upload(const pglr::CmdUpload &cmd);
    bool reuse_clut_load(uint64_t key, const gstex::Tex0 &tex);
    bool same_palette(Texture &entry, const gstex::Tex0 &format);
    Texture &resident_texture(uint64_t key, size_t bytes);
    void unlink_raw_snapshot(Texture &entry);
    void touch_raw_snapshot(Texture &entry);
    void drop_raw_snapshot(Texture &entry);
    struct ModelPart {
        const void *data = nullptr;
        uint16_t qwc = 0, tex = 0;
        uint8_t mode = 0;
        bool decoded = false;
        gt3vif::Mesh mesh;
        GlesSprites::ModelGeometry geometry;
        bool geometryAttempted = false;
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
    void set_picture_scale(int pictureW, int pictureH, int renderScale);
    Extent bounded_size(double width, double height) const;
    Extent native_size(const Frame &frame) const;
    bool prepare(Frame &frame);
    void use_gs_resolution(Frame &frame);
    void note_environment_source(uint32_t block, const Frame &frame);
    void set_environment_size(uint32_t block, Frame &frame);
    Frame *color_source(const gstex::Tex0 &format);
    bool resize_target(GlesRenderTarget &target, int width, int height, bool preserveColor = false);
    void recycle(GlesRenderTarget &target);
    Depth *depth(uint32_t block, uint32_t psm, int width, int height, int nativeW, int nativeH);
    bool copy_depth(Frame &frame, uint32_t block, const pgl::gs::DrawState &state, const pgl::gs::Regs &regs,
                    const pgl::prim::GsVertex *vertices, int count);
    bool draw(const pglr::CmdPrim &prim);
    void project_immediate(const pgl::prim::GsVertex *vertices, int count, pgl::gs::PrimType type,
                           const GlesSprites::View &view, const std::array<float, 3> *stq, float texW, float texH);
    struct ModelBatch {
        const pglr::CmdModel &command;
        const gt3vif::Mesh &mesh;
        const gt3vif::Batch &batch;
        unsigned overlay;
        float flare;
        GlesSprites::FlareSample flareSample;
        ModelPart *cache;
    };
    bool draw(uint32_t bits, const pgl::prim::GsVertex *vertices, int count,
              const pglr::CmdStrip *strip = nullptr, const pglr::CmdTri16 *tri16 = nullptr,
              const ModelBatch *model = nullptr, const std::array<float, 3> *stq = nullptr);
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
    void set_general_register(unsigned reg, uint64_t value);
    void flush(const pglr::CmdRegs &regs);
    bool texture_source(const TexSource &source);
    void texture(GlesSprites::Texture &binding, const gstex::Tex0 &format, uint64_t texa, uint64_t texclut);
    void replacement(GlesSprites::Texture &binding, Texture &texture, const gstex::TexSpace &space,
                     const gstex::Tex0 &format, const gstex::ClutBuffer &clut, const gstex::Texa &alpha,
                     const android_textures::PaletteBlocks *mask, bool isolated);
    bool uses_source(uint64_t tex0) const;

    pgl::gs::Regs contexts_[2]{};
    struct Translated {
        pgl::gs::DrawState state;
        uint32_t prim = 0;
        bool valid = false;
    } translated_[2]{};
    // Only valid inside submit(). Clears update the changed mask; effect
    // commands that set their own GL state invalidate both.
    struct WriteMasks {
        int color = -1, depth = -1;
    } writeMasks_;
    pgl::prim::GsVertex gifVertex_{};
    pgl::prim::GsVertex gifFirst_{};
    std::vector<pgl::prim::GsVertex> gifVertices_;
    std::array<float, 3> gifStq_{0, 0, 1};
    std::vector<std::array<float, 3>> gifTexcoords_;
    uint32_t gifPrim_ = 0;
    bool gifHalfPair_ = false;
    uint64_t bitbltbuf_ = 0, trxpos_ = 0, trxreg_ = 0;
    pglr::CmdUpload transfer_{};
    size_t transferBytes_ = 0;
    std::vector<uint8_t> transferData_;
    int clutBase_[2] = {-1, -1};
    std::unordered_map<uint32_t, Frame> targets_;
    std::unordered_map<uint32_t, Depth> depths_;
    // Classification survives retirement of the per-frame GS buffer.
    std::array<EnvTarget, gstex::GS_MEM_BLOCKS / gstex::GS_PAGE_BLOCKS> envTargets_{};
    std::list<std::pair<uint64_t, Texture>> residentTextures_;
    std::unordered_map<uint64_t, decltype(residentTextures_)::iterator> residentIndex_;
    size_t residentBytes_ = 0;
    // Separate LRU of residents that own a raw snapshot; links live in Texture.
    Texture *rawNewest_ = nullptr, *rawOldest_ = nullptr;
    size_t residentRawBytes_ = 0;
    GsTextureEpochs textureEpochs_;
    gstex::TexSpace vram_;
    gstex::TexSpace sourceVram_;
    Texture sourceTexture_;
    android_textures::PaletteBlocks sourcePalette_;
    android_textures::Replacements replacements_;
    const Texture *stagedTexture_ = nullptr;
    uint64_t sourceKey_ = 0, sourceAlpha_ = 0, sourceClut_ = 0;
    bool sourceActive_ = false, sourceReady_ = false, sourceMasked_ = false;
    gstex::ClutBuffer clut_, sourceClutBuffer_;
    struct ClutLoad {
        uint64_t key = 0, epoch = 0;
        size_t bytes = 0;
        std::array<uint8_t, 4 * gstex::GS_BLOCK_BYTES> source;
    } clutLoad_;
    GlesTextureStaging staging_;
    GlesSprites sprites_;
    GlesRenderTarget readbackTarget_{false};
    GlesRenderTarget feedback_{false};
    GlesRenderTarget depthFeedback_{GlesRenderTarget::Format::Depth};
    struct Spare {
        GlesRenderTarget target;
        uint64_t age = 0;
    };
    std::array<Spare, 8> spares_;
    uint64_t spareBytes_ = 0, spareAge_ = 0;
    std::vector<uint32_t> framePixels_;
    std::vector<uint8_t> planePixels_;
    GlesRenderTarget halfSnapshot_{false};
    std::optional<uint32_t> halfBlock_;
    std::vector<GlesSprites::Vertex> projected_;
    std::vector<uint32_t> immediateIndices_;
    std::unordered_map<const void *, Model> models_;
    gt3vif::Mesh transientModel_;
    uint64_t submission_ = 0;
    Extent picture_{640, 448}, internal_{};
    Extent maxTarget_{}, loggedScene_{};
    int renderScale_ = 0, section_ = -1;
    int reflectionLimit_ = 0, anisotropy_ = 1;
    bool originalEnvironment_ = false;
    uint64_t scaleGeneration_ = 0;
    float designX_ = 1.0f, designY_ = 1.0f;
    float lineWidth_ = 1.0f;
    uint64_t paletteGeneration_ = 1;
    bool sectionOpen_ = false;
    bool countDraws_ = false;
    struct DrawCounts {
        unsigned frames = 0, batches = 0, modelVertices = 0, residentVertices = 0, indexedUploads = 0;
        unsigned offscreen = 0;
        unsigned calls = 0, twoPassCalls = 0, fetchCalls = 0, captures = 0;
        unsigned framebufferReadCalls = 0, dateCalls = 0, partialMaskCalls = 0, shaderBlendCalls = 0;
        unsigned blendAsCalls = 0, blendAdCalls = 0, blendFixCalls = 0, blendWithoutDateOrMaskCalls = 0;
        unsigned blendAs128Calls = 0;
        uint64_t setupNs = 0, bindingNs = 0, rasterNs = 0, verticesNs = 0, submitNs = 0;
        unsigned translations = 0, translationHits = 0, colorMaskUpdates = 0, depthMaskUpdates = 0;
        unsigned textureUploads = 0, sourceUploads = 0, textureEvictions = 0, textureSnapshots = 0;
        unsigned rawSnapshotEvictions = 0;
        unsigned textureMisses = 0, changedTexels = 0, changedTexa = 0, changedPalette = 0;
        unsigned unchangedTexels = 0;
        unsigned clutLoads = 0, clutReloadSkips = 0, paletteComparisons = 0;
    } drawCounts_;
};
