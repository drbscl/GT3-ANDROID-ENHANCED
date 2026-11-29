#include "gles_sprite_executor.h"

#include "engine/pgl/G001_flare.h"
#include "engine/pgl/native/gs_tex_layout.h"
#include "platform/log.h"
#include "platform/settings.h"
#include <android/trace.h>
#include <sys/system_properties.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_set>

namespace {
namespace gs = pgl::gs;
namespace prim = pgl::prim;

uint64_t trace_clock()
{
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

constexpr GLenum kCompare[] = {GL_NEVER, GL_ALWAYS, GL_LESS, GL_LEQUAL, GL_EQUAL,
                              GL_GEQUAL, GL_GREATER, GL_NOTEQUAL};
constexpr GLenum kFixedFactor[] = {GL_ZERO, GL_ONE, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA,
                                   GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR};
constexpr GLenum kBlendOp[] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT};
static_assert(sizeof(kCompare) / sizeof(*kCompare) == static_cast<unsigned>(gs::Compare::NotEqual) + 1);
// Register inputs to gs::translate; texture writes do not change this state.
constexpr uint32_t kTranslateContext = (1u << gs::REG_FRAME) | (1u << gs::REG_XYOFFSET) |
    (1u << gs::REG_FBA) | (1u << gs::REG_ZBUF) | (1u << gs::REG_SCISSOR) |
    (1u << gs::REG_ALPHA) | (1u << gs::REG_TEST);
constexpr uint32_t kTranslateGeneral = (1u << gs::GEN_COLCLAMP) | (1u << gs::GEN_DTHE) |
    (1u << gs::GEN_FOGCOL) | (1u << gs::GEN_PABE) | (1u << gs::GEN_PRMODECONT) |
    (1u << gs::GEN_SCANMSK);
constexpr uint64_t kTextureKey = ~((7ull << 34) | (7ull << 61)); // Ignore TFX/TCC and CLD.
constexpr uint64_t kClutLoadKey = (0x3Full << 20) | (0xFFFFFFull << 37); // PSM, CBP, CPSM, CSM, CSA.
constexpr double kMaxTargetPixels = 16.0 * 1024 * 1024;
constexpr uint64_t kMaxSpareBytes = 64ull * 1024 * 1024;
// Keep a metadata backstop for tiny textures, but let the byte budget govern
// large grids that already churned at 1024 entries with most of it unused.
constexpr size_t kMaxResidentTextures = 4096;
constexpr size_t kMaxResidentBytes = 48u * 1024 * 1024;
constexpr size_t kMaxResidentRawBytes = 16u * 1024 * 1024;

enum class Rejection {
    PrimCommand, ModelCommand, PrimPayload, ModelPayload, ModelPart, ModelLighting, ModelFlare,
    DecodePacket, ModelDecode, ModelBatch, GsState, MissingTarget, TargetFormat, FlareFeedback,
    DepthCopy, PrepareTarget, DepthTarget, TextureCoordinates, DepthSource, DepthFeedback,
    PrepareSource, ColorFeedback, TextureSource, VuProgram, Count,
};

// Keep initial samples and occasional repeats without flooding logcat when
// the same draw fails on consecutive frames. Other causes have their own count.
bool report_rejection(Rejection reason)
{
    static thread_local std::array<uint64_t, static_cast<size_t>(Rejection::Count)> occurrences{};
    const uint64_t n = ++occurrences[static_cast<size_t>(reason)];
    return n <= 2 || (n & (n - 1)) == 0;
}

uint64_t target_bytes(const GlesRenderTarget &target)
{
    return uint64_t(target.width()) * target.height() *
           (target.format() == GlesRenderTarget::Format::ColorDepth ? 8 : 4);
}

bool upload_image(gstex::TexSpace &space, const pglr::CmdUpload &cmd)
{
    if (!cmd.data || cmd.w <= 0 || cmd.h <= 0 || cmd.dx < 0 || cmd.dy < 0 || !gstex::psm_valid(cmd.dpsm) ||
        cmd.w > 4096 || cmd.h > 4096 || cmd.dx > 2047 || cmd.dy > 2047)
        return false;
    const gstex::Transfer transfer{cmd.dbp, cmd.dbw, cmd.dpsm, uint32_t(cmd.dx), uint32_t(cmd.dy),
                                   uint32_t(cmd.w), uint32_t(cmd.h)};
    return space.upload(transfer, cmd.data, gstex::image_bytes(cmd.dpsm, transfer.w, transfer.h)) ==
           size_t(transfer.w) * transfer.h;
}

bool blend(const gs::Blend &b)
{
    if (b.ad != gs::AdMode::None || !b.exact)
        return false;
    if (!b.enable) {
        glDisable(GL_BLEND);
        return true;
    }
    // FIX forms expressible by the ordinary blend unit, without changing
    // the alpha value written to the target.
    if (b.c != gs::CSource::Fix || b.fix > 128 || b.premul != gs::ColorPremul::None)
        return false;
    glEnable(GL_BLEND);
    glBlendColor(0, 0, 0, b.fix * (1.0f / 128.0f));
    glBlendEquationSeparate(kBlendOp[static_cast<unsigned>(b.op)], GL_FUNC_ADD);
    glBlendFuncSeparate(kFixedFactor[static_cast<unsigned>(b.src)], kFixedFactor[static_cast<unsigned>(b.dst)],
                        GL_ONE, GL_ZERO);
    return true;
}

bool depth_only_passes(const gs::DrawState &state)
{
    if (!state.depthTest || state.date)
        return false;
    bool writesDepth = false;
    for (unsigned p = 0; p < state.passCount; ++p) {
        // Partially masked channels also set writeMask bits in GS translation.
        if (state.pass[p].writeMask)
            return false;
        writesDepth |= state.pass[p].depthWrite;
    }
    return writesDepth;
}

bool decode_part(const VifModel &model, int i, const gt3vif::DecodeOptions &options, gt3vif::Mesh &mesh)
{
    const auto &part = model.part[i];
    mesh.clear();
    mesh.mode = model.mode;
    if (!gt3vif::decodePart(part.data, part.qwc, part.tex, i, model.mode, options, mesh)) {
        if (report_rejection(Rejection::DecodePacket))
            pclog::write("GLES: VIF model %p part %d: %s", &model, i,
                         mesh.warnings.empty() ? "cannot decode packet" : mesh.warnings.front().c_str());
        return false;
    }
    for (auto &batch : mesh.batches) {
        auto *indices = mesh.indices.data();
        for (uint32_t k = batch.firstIndex; k < batch.firstIndex + batch.indexCount; k += 3) {
            // The decoder puts the GS kicking vertex first. GLES uses the
            // last index as the provoking vertex, so rotate without flipping.
            const uint32_t kick = indices[k];
            indices[k] = indices[k + 1] - batch.firstVertex;
            indices[k + 1] = indices[k + 2] - batch.firstVertex;
            indices[k + 2] = kick - batch.firstVertex;
        }
        if (!batch.indexCount || options.preXyz)
            continue;
        const auto *vertices = mesh.vertices.data() + batch.firstVertex;
        const bool morph = (mesh.attribs & gt3vif::ATTR_MORPH) != 0;
        batch.hasBounds = true;
        for (unsigned axis = 0; axis < 3; ++axis) {
            float low = vertices[0].pos[axis], high = low;
            for (uint32_t j = 0; j < batch.vertexCount; ++j) {
                const float a = vertices[j].pos[axis], b = morph ? vertices[j].pos2[axis] : a;
                if (!std::isfinite(a) || !std::isfinite(b)) {
                    batch.hasBounds = false;
                    break;
                }
                low = std::min(low, std::min(a, b));
                high = std::max(high, std::max(a, b));
            }
            batch.bmin[axis] = low;
            batch.bmax[axis] = high;
        }
    }
    return true;
}

struct ModelProjection {
    float sx, sy, cx, cy;
};

ModelProjection model_projection(const PglrVu1 &vu, const GlesSprites::View &view)
{
    return {
        2.0f * vu.viewScale[0] / view.gsWidth,
        -2.0f * vu.viewScale[1] / view.gsHeight,
        2.0f * (vu.viewCenter[0] - view.offsetX * (1.0f / 16) +
                0.5f * view.gsWidth / view.pixelWidth) / view.gsWidth - 1.0f,
        1.0f - 2.0f * (vu.viewCenter[1] - view.offsetY * (1.0f / 16) +
                       0.4375f * view.gsHeight / view.pixelHeight) / view.gsHeight,
    };
}

bool outside_view(const gt3vif::Batch &batch, const PglrVu1 &vu, ModelProjection projection)
{
    // Test homogeneous X/Y clip planes. Unlike a projected rectangle, this
    // also works for boxes spanning the eye, without dividing by W.
    for (unsigned axis = 0; axis < 2; ++axis) {
        const float scale = axis == 0 ? projection.sx : projection.sy;
        const float center = axis == 0 ? projection.cx : projection.cy;
        for (float side : {-1.0f, 1.0f}) {
            float distance = 0, magnitude = 0;
            for (unsigned j = 0; j < 4; ++j) {
                const float a = side * scale * vu.m[j * 4 + axis];
                const float b = (side * center - 1.0f) * vu.m[j * 4 + 3];
                const float coeff = a + b;
                const float lo = j < 3 ? batch.bmin[j] : 1.0f;
                const float hi = j < 3 ? batch.bmax[j] : 1.0f;
                distance += coeff * (coeff < 0 ? hi : lo);
                // Keep a margin for different GPU rounding/contraction,
                // including cancellation in the original W and center terms.
                magnitude += (std::abs(a) + (std::abs(center) + 1.0f) * std::abs(vu.m[j * 4 + 3])) *
                             std::max(std::abs(lo), std::abs(hi));
            }
            if (distance > (1.0f + magnitude) * 1e-5f)
                return true;
        }
    }
    return false;
}

enum class Light { Unlit, Diffuse, Spec2, Spec4, Local, EnvSphere, EnvPanorama, Constant, Flare };

bool environment_pass(uint32_t program)
{
    return program == 0x257 || program == 0x297; // VU1 ENVMTX and ENVMAP
}

struct ProjectedBounds {
    float left = INFINITY, right = -INFINITY, bottom = INFINITY, top = -INFINITY;

    bool include(const GlesSprites::Vertex &v)
    {
        const float w = v.xyzw[3];
        if (!(w > 0) || !std::isfinite(w) || !std::isfinite(v.xyzw[0]) || !std::isfinite(v.xyzw[1]))
            return false;
        const float x = v.xyzw[0] / w, y = v.xyzw[1] / w;
        left = std::min(left, x);
        right = std::max(right, x);
        bottom = std::min(bottom, y);
        top = std::max(top, y);
        return true;
    }

    static float pixel(float ndc, int extent) { return (ndc + 1.0f) * (0.5f * extent); }
};

struct Lighting {
    Light mode;
    int exponent = 0, qwords = 0;
};

std::optional<Lighting> lighting(uint32_t program)
{
    switch (program) {
    case 0x04e: return Lighting{Light::Unlit};
    case 0x057: return Lighting{Light::Spec2, 4, 9};
    case 0x082: return Lighting{Light::Spec2, 8, 9};
    case 0x0af: return Lighting{Light::Spec2, 16, 9};
    case 0x0de: return Lighting{Light::Spec4, 4, 16};
    case 0x115: return Lighting{Light::Spec4, 8, 16};
    case 0x14c: return Lighting{Light::Spec4, 16, 16};
    case 0x185: return Lighting{Light::Diffuse, 0, 9};
    case 0x1ad: return Lighting{Light::Local, 4, 5};
    case 0x1e1: return Lighting{Light::Local, 8, 5};
    case 0x21a: return Lighting{Light::Local, 16, 5};
    case 0x257: return Lighting{Light::EnvSphere, 0, 6};
    case 0x297: return Lighting{Light::EnvPanorama, 0, 6};
    case 0x2db: return Lighting{Light::Constant, 0, 3};
    case 0x2f7: return Lighting{Light::Flare, 0, 1};
    default: return std::nullopt;
    }
}

float dot(const float *a, const float *b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

float specular(float x, int exponent)
{
    const float x2 = x * x, x4 = x2 * x2;
    if (exponent == 4)
        return x4;
    const float x8 = x4 * x4;
    return exponent == 8 ? x8 : x8 * x8;
}

uint32_t model_vertex(const gt3vif::Vertex &in, const PglrModelPart &part, gt3vif::VertexFormat format,
                      Lighting program, float occlusion, float (&pos)[3], GlesSprites::Vertex &out)
{
    const bool morph = format == gt3vif::FMT_MORPH_COLOR || format == gt3vif::FMT_MORPH_FLOAT;
    const auto lerp = [&](float a, float b) { return a + (b - a) * part.morphWeight; };
    float n[3], c[4];
    for (int j = 0; j < 3; ++j) {
        pos[j] = morph ? lerp(in.pos[j], in.pos2[j]) : in.pos[j];
        n[j] = morph ? lerp(in.nrm[j], in.nrm2[j]) : in.nrm[j];
    }
    for (int j = 0; j < 2; ++j)
        out.st[j] = morph ? lerp(in.st[j], in.st2[j]) : in.st[j];
    for (int j = 0; j < 4; ++j)
        c[j] = format == gt3vif::FMT_MORPH_COLOR ? std::trunc(lerp(in.rgba[j], in.rgba2[j])) : in.rgba[j];
    out.hide = part.hideOn == 2 ? 2 : part.hideOn != 0 &&
        std::abs(pos[0] - part.hideC[0]) <= part.hideH[0] &&
        std::abs(pos[1] - part.hideC[1]) <= part.hideH[1] &&
        std::abs(pos[2] - part.hideC[2]) <= part.hideH[2] ? 1 : 0;

    const auto &l = part.light;
    const auto direction = [&](int i, int j) { return std::max(0.0f, l[i][j]*n[0] + l[i+1][j]*n[1] + l[i+2][j]*n[2]); };
    switch (program.mode) {
    case Light::Unlit:
        break;
    case Light::Diffuse:
    case Light::Spec2:
    case Light::Spec4: {
        float d[4];
        for (int j = 0; j < 4; ++j)
            d[j] = direction(0, j);
        if (program.mode == Light::Spec2) {
            d[2] = specular(d[2], program.exponent);
            d[3] = specular(d[3], program.exponent);
        }
        const bool spec4 = program.mode == Light::Spec4;
        for (int j = 0; j < 4; ++j)
            c[j] = l[3][j] + l[4][j]*d[0] + l[5][j]*d[1] + l[6][j]*d[2] + l[7][j]*d[3];
        if (spec4) {
            for (int j = 0; j < 4; ++j) {
                const float weight = specular(direction(8, j), program.exponent);
                for (int k = 0; k < 4; ++k)
                    c[k] += l[11 + j][k] * weight;
            }
        }
        for (int j = 0; j < 4; ++j)
            c[j] = std::min(c[j], l[spec4 ? 15 : 8][j]);
        break;
    }
    case Light::Local:
    case Light::EnvSphere:
    case Light::EnvPanorama: {
        const float v[]{pos[0] - l[3][0], pos[1] - l[3][1], pos[2] - l[3][2]};
        const float vn = dot(v, n), iv = 1.0f / std::sqrt(std::max(dot(v, v), 1e-30f));
        const float r[]{v[0] - 2*vn*n[0], v[1] - 2*vn*n[1], v[2] - 2*vn*n[2]};
        const auto reflection = [&](int j) { return r[0]*l[0][j] + r[1]*l[1][j] + r[2]*l[2][j]; };
        if (program.mode == Light::Local) {
            const float s = specular(std::max(0.0f, reflection(0) * iv), program.exponent);
            for (int j = 0; j < 3; ++j)
                c[j] = l[4][j] * s;
            c[3] = 128.0f;
        } else {
            const float x = reflection(0) * iv, y = reflection(1) * iv, z = reflection(2) * iv;
            if (program.mode == Light::EnvSphere) {
                const float m = 0.5f / std::sqrt(std::max(x*x + y*y + (z+1)*(z+1), 1e-30f));
                out.st[0] = 0.5f + x*m;
                out.st[1] = 0.5f - y*m;
            } else {
                float turn = 0;
                if (x != 0 || z != 0) {
                    if (x >= z)
                        turn = x >= -z ? z/x : 6-x/z;
                    else
                        turn = x >= -z ? 2-x/z : 4+z/x;
                }
                out.st[0] = l[0][3] * turn + l[1][3];
                out.st[1] = l[2][3] * (y*y*y + 2*y) + l[3][3];
            }
            for (int j = 0; j < 4; ++j)
                c[j] *= l[4][j] + l[5][j] * std::min(vn * iv, 0.0f);
        }
        break;
    }
    case Light::Constant:
        for (int j = 0; j < 4; ++j)
            c[j] = std::min(c[j]*l[0][j] + l[2][j], l[1][j]);
        break;
    case Light::Flare:
        for (int j = 0; j < 3; ++j)
            c[j] *= l[0][j];
        c[3] *= occlusion * (1.0f / 255.0f);
        break;
    }
    uint32_t color = 0;
    for (int j = 0; j < 4; ++j)
        color |= static_cast<uint32_t>(std::min(255.0f, std::max(0.0f, c[j]))) << (8 * j);
    return color;
}

using Triangle = std::array<std::array<uint32_t, 3>, 3>;

Triangle triangle_key(const gt3vif::Mesh &mesh, const gt3vif::Batch &batch, uint32_t index)
{
    Triangle triangle;
    for (unsigned i = 0; i < 3; ++i) {
        const auto &p = mesh.vertices[batch.firstVertex + mesh.indices[index + i]].pos;
        for (unsigned j = 0; j < 3; ++j) {
            triangle[i][j] = 0; // Canonicalize signed zero.
            if (p[j] != 0)
                std::memcpy(&triangle[i][j], &p[j], sizeof(p[j]));
        }
    }
    std::sort(triangle.begin(), triangle.end());
    return triangle;
}

enum class FlareAxis { Width, Height };

std::array<float, 64> flare_weights(int width, int height, FlareAxis axis)
{
    const int extent = axis == FlareAxis::Width ? width : height;
    std::array<float, 64> weights{};
    weights[0] = 1.0f;
    if (width < 2)
        return weights;
    const auto halve = [](int n) { return std::max(1, (n & 1) ? n - 1 : n / 2); };
    int a = std::min(width, 64), b = width < 18 ? a : std::min(height, 64);
    int input[16], output[16], steps = 0;
    while (a >= 2 || b >= 2) {
        const int na = halve(a), nb = halve(b);
        input[steps] = axis == FlareAxis::Width ? a : b;
        output[steps++] = axis == FlareAxis::Width ? na : nb;
        a = na;
        b = nb;
    }
    // Apply the transpose of each in-place bilinear halving, in reverse.
    // A later step can read a pixel the previous step did not overwrite.
    while (steps > 0) {
        --steps;
        const int n = output[steps];
        std::array<float, 64> distributed{};
        for (int k = 0; k < n; ++k) {
            const float t = 0.5f + float(k * input[steps]) / n;
            const int i = static_cast<int>(t);
            const float frac = t - i;
            distributed[std::min(i, 63)] += weights[k] * (1.0f - frac);
            distributed[std::min(i + 1, 63)] += weights[k] * frac;
        }
        std::fill_n(weights.begin(), n, 0.0f);
        for (size_t k = 0; k < weights.size(); ++k)
            weights[k] += distributed[k];
    }
    std::fill(weights.begin() + std::clamp(extent + 1, 1, 64), weights.end(), 0.0f);
    return weights;
}
}

bool GlesSpriteExecutor::submit(const pglr::CmdList &list, const Sublists *sublists,
                                int pictureW, int pictureH, int renderScale)
{
    set_picture_scale(pictureW, pictureH, renderScale);
    replacements_.begin_frame();
    reflectionLimit_ = settings::car_reflection_min_px();
    anisotropy_ = settings::anisotropic_filtering();
    originalEnvironment_ = settings::env_map_detail() == settings::EnvMapDetail::original;
    section_ = -1;
    countDraws_ = ATrace_isEnabled();
    if (!countDraws_)
        drawCounts_ = {};
    // File-backed model memory can disappear without a renderer callback.
    // Drop idle decoded copies; never dereference their old packet addresses.
    if ((++submission_ & 255) == 0) {
        for (auto it = models_.begin(); it != models_.end();) {
            if (submission_ - it->second.used > 1024 && it->second.overlay == 0)
                it = models_.erase(it);
            else
                ++it;
        }
    }
    designX_ = designY_ = 1.0f;
    lineWidth_ = 1.0f;
    halfBlock_.reset();
    writeMasks_ = {};
    const bool executed = sprites_.init() && execute(list, sublists, 0);
    if (sectionOpen_) {
        ATrace_endSection();
        sectionOpen_ = false;
    }
    if (countDraws_ && ++drawCounts_.frames == 16) {
        const auto &p = drawCounts_;
        pclog::write("GLES trace: %u frames, %u batches, %u model vertices (%u resident), %u indexed uploads, "
                     "%u draws (%u on two-pass batches, %u framebuffer fetch), %u destination copies",
                     p.frames, p.batches, p.modelVertices, p.residentVertices, p.indexedUploads,
                     p.calls, p.twoPassCalls, p.fetchCalls, p.captures);
        pclog::write("GLES trace: %u framebuffer-read draws (overlapping reasons): "
                     "GS DATE %u, partial per-bit mask %u, shader blend %u (C=As %u, C=Ad %u, C=FIX %u), "
                     "shader blend without DATE or mask %u; C=As with GS alpha compare guaranteeing As=128 before FBA %u",
                     p.framebufferReadCalls, p.dateCalls, p.partialMaskCalls, p.shaderBlendCalls,
                     p.blendAsCalls, p.blendAdCalls, p.blendFixCalls, p.blendWithoutDateOrMaskCalls, p.blendAs128Calls);
        const double perFrame = 1e-6 / p.frames;
        pclog::write("GLES trace: CPU wall ms/frame: texture %.2f, raster %.2f, vertices %.2f, draw %.2f",
                     p.bindingNs * perFrame, p.rasterNs * perFrame, p.verticesNs * perFrame, p.submitNs * perFrame);
        pclog::write("GLES trace: draw setup %.2f ms/frame; %u GS state cache hits, %u misses; "
                     "%u draw color masks, %u draw depth masks set", p.setupNs * perFrame,
                     p.translationHits, p.translations, p.colorMaskUpdates, p.depthMaskUpdates);
        pclog::write("GLES trace: %u off-screen model batches skipped", p.offscreen);
        pclog::write("GLES trace: %u texture uploads (%u isolated), %u evictions, %u self-read snapshots; "
                     "%zu textures, %.1f MiB resident", p.textureUploads, p.sourceUploads, p.textureEvictions,
                     p.textureSnapshots, residentTextures_.size(), residentBytes_ / (1024.0 * 1024.0));
        pclog::write("GLES trace: %.1f MiB raw texture snapshots, %u raw budget evictions",
                     residentRawBytes_ / (1024.0 * 1024.0), p.rawSnapshotEvictions);
        pclog::write("GLES trace: refresh causes: %u misses, %u texel writes, %u TEXA, %u CLUT; %u unchanged on bind",
                     p.textureMisses, p.changedTexels, p.changedTexa, p.changedPalette, p.unchangedTexels);
        pclog::write("GLES trace: %u CLUT loads, %u identical CSM1 reloads skipped, %u resident palette comparisons",
                     p.clutLoads, p.clutReloadSkips, p.paletteComparisons);
        drawCounts_ = {};
    }
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR)
        pclog::write("GLES: frame execution GL error 0x%04x", error);
    return executed && error == GL_NO_ERROR;
}

bool GlesSpriteExecutor::execute(const pglr::CmdList &list, const Sublists *sublists, unsigned depth)
{
    if (depth >= 32)
        return false;
    for (size_t i = 0; i < list.size(); ++i) {
        const auto type = list.type(i);
        if (type == pglr::CMD_SUBCALL && sublists) {
            const auto &call = *static_cast<const pglr::CmdSubcall *>(list.payload(i));
            const auto found = sublists->find(call.key);
            if (found == sublists->end() || !execute(found->second, sublists, depth + 1)) {
                pclog::write("GLES: invalid GS sublist at command %zu", i);
                return false;
            }
        } else if (!command(type, list.payload(i))) {
            const bool model = type == pglr::CMD_MODEL;
            if (model || type == pglr::CMD_PRIM) {
                if (report_rejection(model ? Rejection::ModelCommand : Rejection::PrimCommand)) {
                    pclog::write("GLES: command %u rejected at %zu/%zu (submit %llu section %d list depth %u)",
                                 unsigned(type), i, list.size(), static_cast<unsigned long long>(submission_),
                                 section_, depth);
                    // A rejected scene draw can prevent the one-shot race
                    // afterimage capture from populating its texture planes.
                    for (size_t j = i + 1; j < list.size(); ++j) {
                        if (list.type(j) != pglr::CMD_PFX_SPLIT)
                            continue;
                        const auto &split = *static_cast<const pglr::CmdPfxSplit *>(list.payload(j));
                        pclog::write("GLES: discarded plane capture at %zu: src=0x%x RGB=0x%x/0x%x/0x%x (%dx%d)",
                                     j, split.src, split.r, split.g, split.b, split.w, split.h);
                    }
                }
            } else {
                pclog::write("GLES: unsupported or invalid GS command %u at index %zu", unsigned(type), i);
            }
            return false;
        }
    }
    return true;
}

bool GlesSpriteExecutor::command(pglr::CmdType type, const void *payload)
{
    switch (type) {
    case pglr::CMD_TARGET: return define_target(*static_cast<const pglr::CmdTarget *>(payload));
    case pglr::CMD_REGS:
        flush(*static_cast<const pglr::CmdRegs *>(payload));
        return true;
    case pglr::CMD_AD: {
        const auto &write = *static_cast<const pglr::CmdAd *>(payload);
        return write_ad(write.addr, write.value);
    }
    case pglr::CMD_UPLOAD: return upload(*static_cast<const pglr::CmdUpload *>(payload));
    case pglr::CMD_TEX1_UPLOAD: return upload_tex1(*static_cast<const TexSource *>(payload));
    case pglr::CMD_TEX_SOURCE: return texture_source(*static_cast<const TexSource *>(payload));
    case pglr::CMD_PRIM: return draw(*static_cast<const pglr::CmdPrim *>(payload));
    case pglr::CMD_STRIP: return draw_strip(*static_cast<const pglr::CmdStrip *>(payload));
    case pglr::CMD_TRI16: return draw_tri16(*static_cast<const pglr::CmdTri16 *>(payload));
    case pglr::CMD_MODEL: return draw_model(*static_cast<const pglr::CmdModel *>(payload));
    case pglr::CMD_GIF: return gif(*static_cast<const pglr::CmdGif *>(payload));
    case pglr::CMD_READBACK: writeMasks_ = {}; return readback(*static_cast<const pglr::CmdReadback *>(payload));
    case pglr::CMD_HALF_BLEND: return half_blend(*static_cast<const pglr::CmdHalfBlend *>(payload));
    case pglr::CMD_PFX_COLOR: writeMasks_ = {}; return color_correct(*static_cast<const pglr::CmdPfxColor *>(payload));
    case pglr::CMD_PFX_SPLIT: writeMasks_ = {}; return split_planes(*static_cast<const pglr::CmdPfxSplit *>(payload));
    case pglr::CMD_FLARE_QUERY: writeMasks_ = {}; return flare_query(*static_cast<const PglrFlareQuery *>(payload));
    case pglr::CMD_POST_AA: writeMasks_ = {}; return post_aa(*static_cast<const pglr::CmdPostAa *>(payload));
    case pglr::CMD_GPU_SECTION: return gpu_section(static_cast<const pglr::CmdSection *>(payload)->id);
    case pglr::CMD_LINE_WIDTH:
        lineWidth_ = static_cast<const pglr::CmdLineWidth *>(payload)->px;
        return true;
    case pglr::CMD_DESIGN: {
        const auto &design = *static_cast<const pglr::CmdDesign *>(payload);
        designX_ = design.kx;
        designY_ = design.ky;
        return true;
    }
    default: return false;
    }
}

void GlesSpriteExecutor::set_picture_scale(int pictureW, int pictureH, int renderScale)
{
    if (!maxTarget_.width) {
        GLint texture, viewport[2];
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &texture);
        glGetIntegerv(GL_MAX_VIEWPORT_DIMS, viewport);
        maxTarget_ = {std::min(texture, viewport[0]), std::min(texture, viewport[1])};
    }
    if (pictureW <= 0 || pictureH <= 0) {
        pictureW = picture_.width; // A detached window keeps its last scale and resources.
        pictureH = picture_.height;
    }
    if (pictureW == picture_.width && pictureH == picture_.height && renderScale == renderScale_)
        return;
    picture_ = {pictureW, pictureH};
    renderScale_ = renderScale;
    const Extent size = bounded_size(double(pictureW) * renderScale / 100, double(pictureH) * renderScale / 100);
    if (size.width != internal_.width || size.height != internal_.height) {
        internal_ = size;
        ++scaleGeneration_;
    }
}

GlesSpriteExecutor::Extent GlesSpriteExecutor::bounded_size(double width, double height) const
{
    // One bound for both axes: keep the picture's shape at the device and memory limits.
    const double area = width * height;
    const double ratio = std::min({1.0, maxTarget_.width / width, maxTarget_.height / height,
                                   area > kMaxTargetPixels ? std::sqrt(kMaxTargetPixels / area) : 1.0});
    const auto pixels = [&](double size) {
        return std::max(1, int(ratio < 1.0 ? std::floor(size * ratio) : std::lround(size)));
    };
    return {pixels(width), pixels(height)};
}

GlesSpriteExecutor::Extent GlesSpriteExecutor::native_size(const Frame &frame) const
{
    if (frame.gsResolution || frame.envNative)
        return {frame.width, frame.height};
    // The display buffer can be a 640x224 GS field; like PC it stores a full progressive picture.
    const int vmul = frame.width >= 512 && frame.height <= 256 ? 2 : 1;
    return bounded_size(frame.width * double(frame.dx) * internal_.width / 640,
                        frame.height * double(frame.dy) * vmul * internal_.height / 448);
}

void GlesSpriteExecutor::recycle(GlesRenderTarget &target)
{
    const uint64_t bytes = target_bytes(target);
    if (!bytes || bytes > kMaxSpareBytes)
        return;
    Spare *slot;
    for (;;) {
        slot = nullptr;
        Spare *oldest = nullptr;
        for (auto &spare : spares_) {
            if (!spare.target.framebuffer())
                slot = &spare;
            else if (!oldest || spare.age < oldest->age)
                oldest = &spare;
        }
        if (slot && spareBytes_ + bytes <= kMaxSpareBytes)
            break;
        spareBytes_ -= target_bytes(oldest->target);
        GlesRenderTarget discarded;
        discarded.swap(oldest->target);
    }
    // A parked color FBO must not pin a live/shared depth texture.
    target.detach_shared_depth();
    target.swap(slot->target);
    slot->age = ++spareAge_;
    spareBytes_ += bytes;
}

bool GlesSpriteExecutor::resize_target(GlesRenderTarget &target, int width, int height, bool preserveColor)
{
    if (target.width() == width && target.height() == height)
        return true;
    GlesRenderTarget next(target.format());
    for (auto &spare : spares_) {
        if (spare.target.width() == width && spare.target.height() == height && spare.target.format() == target.format()) {
            spareBytes_ -= target_bytes(spare.target);
            next.swap(spare.target);
            break;
        }
    }
    if (!next.resize(width, height))
        return false;
    if (preserveColor && target.colorTexture()) {
        glDisable(GL_SCISSOR_TEST);
        target.blit(next.framebuffer(), {0, 0, target.width(), target.height()}, {0, 0, width, height}, GL_LINEAR);
    }
    recycle(target);
    target.swap(next);
    return true;
}

void GlesSpriteExecutor::use_gs_resolution(Frame &frame)
{
    if (!frame.gsResolution) {
        frame.gsResolution = true;
        frame.sizeDirty = true;
    }
}

void GlesSpriteExecutor::set_environment_size(uint32_t block, Frame &frame)
{
    bool native = false;
    if (originalEnvironment_ && frame.width <= 256 && frame.height <= 256 &&
        block < gstex::GS_MEM_BLOCKS && block % gstex::GS_PAGE_BLOCKS == 0) {
        const auto &hint = envTargets_[block / gstex::GS_PAGE_BLOCKS];
        native = hint.lastRead && submission_ - hint.lastRead <= 1 &&
                 hint.width == frame.width && hint.height == frame.height && hint.psm == frame.psm;
    }
    frame.sizeDirty |= frame.envNative != native;
    frame.envNative = native;
}

void GlesSpriteExecutor::note_environment_source(uint32_t block, const Frame &frame)
{
    if (frame.width > 256 || frame.height > 256 || block >= gstex::GS_MEM_BLOCKS || block % gstex::GS_PAGE_BLOCKS)
        return;
    envTargets_[block / gstex::GS_PAGE_BLOCKS] = {submission_, frame.width, frame.height, frame.psm};
}

GlesSpriteExecutor::Frame *GlesSpriteExecutor::color_source(const gstex::Tex0 &format)
{
    if (uses_source(format.encode()) || gstex::psm_indexed(format.psm) || gstex::psm_depth(format.psm))
        return nullptr;
    const auto found = targets_.find(format.tbp0);
    return found != targets_.end() && found->second.declared && !gstex::psm_depth(found->second.psm)
        ? &found->second : nullptr;
}

bool GlesSpriteExecutor::define_target(const pglr::CmdTarget &cmd)
{
    if (cmd.w < 0) {
        if (halfBlock_ == cmd.base)
            halfBlock_.reset();
        if (const auto found = targets_.find(cmd.base); found != targets_.end()) {
            recycle(found->second.target);
            targets_.erase(found);
        }
        if (const auto found = depths_.find(cmd.base); found != depths_.end()) {
            const GLuint depth = found->second.target.depthTexture();
            for (auto &entry : targets_)
                entry.second.target.detach_depth(depth);
            recycle(found->second.target);
            depths_.erase(found);
        }
        return true;
    }
    if (!cmd.w || cmd.h <= 0)
        return false;
    const bool detail = cmd.dx > 0.0f;
    if (!detail && cmd.psm != gs::PSMCT32 && cmd.psm != gs::PSMCT24 &&
        cmd.psm != gs::PSMCT16 && cmd.psm != gs::PSMCT16S && !gstex::psm_depth(cmd.psm))
        return false;

    auto &frame = targets_[cmd.base];
    if (frame.width != cmd.w || frame.height != cmd.h) {
        frame.dx = frame.dy = 1.0f;
        frame.declared = false;
        frame.needsClear = true;
        frame.sizeDirty = true;
        frame.gsResolution = false;
    }
    frame.width = cmd.w;
    frame.height = cmd.h;
    if (detail) {
        const float dx = std::clamp(cmd.dx, 1.0f, 16.0f);
        const float dy = std::clamp(cmd.dy, 1.0f, 16.0f);
        frame.sizeDirty |= frame.dx != dx || frame.dy != dy;
        frame.dx = dx;
        frame.dy = dy;
    } else {
        frame.needsClear |= frame.psm != cmd.psm;
        frame.psm = cmd.psm;
        frame.declared = true;
        set_environment_size(cmd.base, frame);
    }
    return true;
}

bool GlesSpriteExecutor::prepare(Frame &frame)
{
    if (frame.sizeDirty || frame.scaleGeneration != scaleGeneration_) {
        const Extent size = native_size(frame);
        if (!resize_target(frame.target, size.width, size.height, !frame.needsClear))
            return false;
        frame.sizeDirty = false;
        frame.scaleGeneration = scaleGeneration_;
    }
    if (!frame.needsClear)
        return true;
    frame.target.bind_depth(0);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    writeMasks_.color = gs::WRITE_RGB | gs::WRITE_A;
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    frame.needsClear = false;
    return true;
}

GlesSpriteExecutor::Depth *GlesSpriteExecutor::depth(uint32_t block, uint32_t psm, int width, int height,
                                                   int nativeW, int nativeH)
{
    auto &out = depths_[block];
    if (out.width != width || out.height != height || out.psm != psm ||
        out.target.width() != nativeW || out.target.height() != nativeH) {
        const GLuint previous = out.target.depthTexture();
        if (previous && (out.target.width() != nativeW || out.target.height() != nativeH))
            for (auto &entry : targets_)
                entry.second.target.detach_depth(previous);
        if (!resize_target(out.target, nativeW, nativeH))
            return nullptr;
        out.target.bind();
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        writeMasks_.depth = GL_TRUE;
        glClearDepthf(0);
        glClear(GL_DEPTH_BUFFER_BIT);
        out.width = width;
        out.height = height;
        out.psm = psm;
    }
    return &out;
}

bool GlesSpriteExecutor::copy_depth(Frame &frame, uint32_t block, const gs::DrawState &state, const gs::Regs &regs,
                                    const prim::GsVertex *vertices, int count)
{
    if (state.prim.type != gs::PrimType::Sprite || !state.prim.tme || !state.prim.fst ||
        (state.depthTest && state.depthFunc != gs::Compare::Always) || state.depthWrite ||
        state.date || state.scanmask || state.alphaFunc != gs::Compare::Always)
        return false;
    const auto tex = gstex::Tex0::decode(regs.reg[gs::REG_TEX0]);
    const auto found = depths_.find(tex.tbp0);
    if (found == depths_.end() || tex.tbp0 == block || tex.psm != frame.psm || found->second.psm != frame.psm)
        return false;
    const Depth &src = found->second;
    const Extent size = native_size(frame);
    auto *dst = depth(block, frame.psm, frame.width, frame.height, size.width, size.height);
    if (!dst)
        return false;
    const auto &s = src.target;
    const auto &d = dst->target;
    const float sx = float(s.width()) / src.width, sy = float(s.height()) / src.height;
    const float dx = float(d.width()) / dst->width, dy = float(d.height()) / dst->height;
    const auto x = [&](int v) { return std::lround((v - int(state.offset.ofx)) * (dx / 16.0f)); };
    const auto y = [&](int v) { return d.height() - std::lround((v - int(state.offset.ofy)) * (dy / 16.0f)); };
    const int left = std::clamp<int>(std::lround(state.scissor.x0 * dx), 0, d.width());
    const int right = std::clamp<int>(std::lround((state.scissor.x1 + 1) * dx), left, d.width());
    const int top = std::clamp<int>(std::lround(state.scissor.y0 * dy), 0, d.height());
    const int bottom = std::clamp<int>(std::lround((state.scissor.y1 + 1) * dy), top, d.height());
    glEnable(GL_SCISSOR_TEST);
    glScissor(left, d.height() - bottom, right - left, bottom - top);
    for (int i = 0; i + 1 < count; i += 2) {
        const auto &a = vertices[i], &b = vertices[i + 1];
        // The GS sprite builder adds half a texel to the FST endpoints.
        const int u0 = std::lround((int(a.u) - 8) * (sx / 16.0f));
        const int u1 = std::lround((int(b.u) - 8) * (sx / 16.0f));
        const int v0 = s.height() - std::lround((int(a.v) - 8) * (sy / 16.0f));
        const int v1 = s.height() - std::lround((int(b.v) - 8) * (sy / 16.0f));
        s.blit(d.framebuffer(), {u0, v1, u1, v0}, {int(x(a.x)), int(y(b.y)), int(x(b.x)), int(y(a.y))}, GL_NEAREST);
    }
    return true;
}

bool GlesSpriteExecutor::half_blend(const pglr::CmdHalfBlend &cmd)
{
    if (cmd.begin) {
        halfBlock_.reset();
        const auto it = targets_.find(cmd.base);
        if (it == targets_.end())
            return false;
        auto &frame = it->second;
        if (!frame.declared || frame.psm != cmd.psm || frame.width != cmd.w || frame.height != cmd.h || !prepare(frame))
            return false;
        const int w = frame.target.width(), h = frame.target.height();
        if (!resize_target(halfSnapshot_, w, h))
            return false;
        const GlesRenderTarget::Rect rect{0, 0, w, h};
        glDisable(GL_SCISSOR_TEST);
        frame.target.blit(halfSnapshot_.framebuffer(), rect, rect, GL_NEAREST);
        halfBlock_ = cmd.base;
        return true;
    }
    if (!halfBlock_)
        return true;
    const auto it = targets_.find(*halfBlock_);
    halfBlock_.reset();
    if (it == targets_.end())
        return true;
    auto &frame = it->second;
    const int w = frame.target.width(), h = frame.target.height();
    if (frame.needsClear || w != halfSnapshot_.width() || h != halfSnapshot_.height())
        return true;

    // Average the old and new RGB. Alpha and depth belong to the new draw.
    frame.target.bind();
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    writeMasks_.color = gs::WRITE_RGB;
    glEnable(GL_BLEND);
    glBlendColor(0, 0, 0, 0.5f);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
    const GlesSprites::Vertex triangle[]{
        {{-1, -1, 0, 1}, {0, 0}, 0xffffffffu},
        {{ 3, -1, 0, 1}, {2.0f * w, 0}, 0xffffffffu},
        {{-1,  3, 0, 1}, {0, 2.0f * h}, 0xffffffffu},
    };
    const GlesSprites::Texture colors{halfSnapshot_.colorTexture(), {1, 1}, 1, true, false, false};
    sprites_.load_triangles(triangle, 3);
    sprites_.draw_triangles(GL_TRIANGLES, 0, 3, false, &colors, {}, nullptr);
    return true;
}

bool GlesSpriteExecutor::readback(const pglr::CmdReadback &read)
{
    if (read.flags & ~pglr::READBACK_FLARE)
        return false;
    // Result-disc vertices sample the strip directly. Only a real CPU
    // consumer (a readback callback) needs to wait for these bytes.
    if ((read.flags & pglr::READBACK_FLARE) && !read.cb)
        return true;
    if ((read.flags & pglr::READBACK_FLARE) &&
        !define_target({read.sbp, 1, gs::PSMCT32, read.w, read.h, 0, 0}))
        return false;
    auto it = targets_.find(read.sbp);
    if (!read.dst || read.spsm != gs::PSMCT32 || it == targets_.end())
        return false;
    auto &frame = it->second;
    if (read.flags & pglr::READBACK_FLARE)
        use_gs_resolution(frame);
    if (!frame.declared || read.w <= 0 || read.h <= 0 || read.sx < 0 || read.sy < 0 ||
        read.sx > frame.width - read.w || read.sy > frame.height - read.h || !prepare(frame))
        return false;

    const auto &target = frame.target;
    const int dw = target.width(), dh = target.height();
    int x = read.sx, y = frame.height - read.sy - read.h;
    GLuint source = target.framebuffer();
    if (dw != frame.width || dh != frame.height) {
        if (!resize_target(readbackTarget_, read.w, read.h))
            return false;
        readbackTarget_.bind();
        const GlesRenderTarget::Rect crop{x, y, x + read.w, y + read.h};
        if (!sprites_.copy_color(target.colorTexture(), frame.width, frame.height, crop, {0, 0, read.w, read.h},
                                 GlesSprites::ColorFilter::Point))
            return false;
        source = readbackTarget_.framebuffer();
        x = y = 0;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
    glReadPixels(x, y, read.w, read.h, GL_RGBA, GL_UNSIGNED_BYTE, read.dst);
    if (glGetError() != GL_NO_ERROR)
        return false;
    const size_t stride = size_t(read.w) * 4;
    auto *pixels = static_cast<uint8_t *>(read.dst);
    for (int i = 0; i < read.h / 2; ++i)
        std::swap_ranges(pixels + i * stride, pixels + (i + 1) * stride, pixels + (read.h - 1 - i) * stride);
    if (read.cb)
        read.cb(read.madr, read.arg);
    return true;
}

bool GlesSpriteExecutor::gpu_section(int id)
{
    static constexpr const char *sections[]{
        "PGL Other", "PGL Scene", "PGL Effects", "PGL Copy", "PGL Replay blur",
        "PGL Weather", "PGL Smoke", "PGL Flare", "PGL Post", "PGL Cars",
        "PGL Target copy", "PGL Flare query", "PGL Post AA",
    };
    static_assert(sizeof(sections) / sizeof(*sections) == PGLR_SEC_COUNT);
    if (id < 0 || id >= PGLR_SEC_COUNT)
        return false;
    section_ = id;
    if (sectionOpen_)
        ATrace_endSection();
    sectionOpen_ = ATrace_isEnabled();
    if (sectionOpen_)
        ATrace_beginSection(sections[id]);
    return true;
}

bool GlesSpriteExecutor::snapshot(Frame &frame)
{
    const auto &source = frame.target;
    const GlesRenderTarget::Rect rect{0, 0, source.width(), source.height()};
    if (!resize_target(feedback_, rect.right, rect.top))
        return false;
    glDisable(GL_SCISSOR_TEST);
    source.blit(feedback_.framebuffer(), rect, rect, GL_NEAREST);
    return true;
}

bool GlesSpriteExecutor::post_aa(const pglr::CmdPostAa &cmd)
{
    auto found = targets_.find(cmd.base);
    if (found == targets_.end())
        return false;
    Frame &frame = found->second;
    if (!frame.declared || frame.width != cmd.w || frame.height != cmd.h || !prepare(frame) || !snapshot(frame))
        return false;
    frame.target.bind();
    return sprites_.antialias(feedback_.colorTexture());
}

bool GlesSpriteExecutor::color_correct(const pglr::CmdPfxColor &cmd)
{
    auto from = targets_.find(cmd.src);
    if (from == targets_.end() || !from->second.declared || !prepare(from->second))
        return false;
    Frame &source = from->second;
    if (!targets_.count(cmd.dst) && !define_target({cmd.dst, cmd.fbw, gs::PSMCT32, cmd.w, cmd.h, 0, 0}))
        return false;
    Frame &output = targets_.at(cmd.dst);
    if (!output.declared || output.width != cmd.w || output.height != cmd.h || !prepare(output))
        return false;
    GLuint texture = source.target.colorTexture();
    if (&source == &output) {
        if (!snapshot(source))
            return false;
        texture = feedback_.colorTexture();
    }
    output.target.bind();
    return sprites_.color_correct(texture, output.target.width(), output.target.height(), cmd);
}

bool GlesSpriteExecutor::split_planes(const pglr::CmdPfxSplit &cmd)
{
    auto from = targets_.find(cmd.src);
    if (from == targets_.end() || !from->second.declared || cmd.w <= 0 || cmd.h <= 0 ||
        cmd.w > 1024 || cmd.h > 1024 || !prepare(from->second))
        return false;
    const auto &source = from->second.target;
    const int width = std::min(from->second.width, cmd.w), height = std::min(from->second.height, cmd.h);
    const size_t pixels = size_t(cmd.w) * cmd.h;
    framePixels_.resize(pixels);
    planePixels_.resize(pixels);
    if (!resize_target(readbackTarget_, cmd.w, cmd.h))
        return false;
    readbackTarget_.bind();
    const int bottom = from->second.height - height;
    if (!sprites_.copy_color(source.colorTexture(), from->second.width, from->second.height,
                             {0, bottom, width, bottom + height}, {0, 0, cmd.w, cmd.h}, GlesSprites::ColorFilter::Linear))
        return false;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readbackTarget_.framebuffer());
    glReadPixels(0, 0, cmd.w, cmd.h, GL_RGBA, GL_UNSIGNED_BYTE, framePixels_.data());
    if (glGetError() != GL_NO_ERROR)
        return false;
    const uint32_t blocks[]{cmd.r, cmd.g, cmd.b};
    for (int channel = 0; channel < 3; ++channel) {
        for (int y = 0; y < cmd.h; ++y) {
            const auto *src = framePixels_.data() + size_t(cmd.h - 1 - y) * cmd.w;
            auto *dst = planePixels_.data() + size_t(y) * cmd.w;
            for (int x = 0; x < cmd.w; ++x)
                dst[x] = static_cast<uint8_t>(src[x] >> (channel * 8));
        }
        if (!upload({blocks[channel], uint32_t((cmd.w + 63) / 64), gstex::PSMT8H, 0, 0,
                     cmd.w, cmd.h, planePixels_.data()}))
            return false;
    }
    return true;
}

bool GlesSpriteExecutor::flare_query(const PglrFlareQuery &query)
{
    auto from = targets_.find(query.frameBlock);
    if (from == targets_.end() || query.frameBlock == query.resultBlock || query.q < 0 ||
        query.resultH <= 0 || query.q / 64 >= query.resultH)
        return false;
    Frame &screen = from->second;
    const int height = query.halfY ? query.frameH / 2 : query.frameH;
    if (!screen.declared || query.frameW != screen.width || height != screen.height ||
        screen.psm != gs::PSMCT32 || !prepare(screen))
        return false;
    if (!define_target({query.resultBlock, 1, gs::PSMCT32, 64, query.resultH, 0, 0}))
        return false;
    Frame &strip = targets_.at(query.resultBlock);
    use_gs_resolution(strip);
    if (!prepare(strip))
        return false;
    // The original game just wrote the depth-tested shape into screen alpha.
    // Reduce those actual results into the strip, without redoing the test.
    const auto wx = flare_weights(query.box[2], std::max(1, query.box[3]), FlareAxis::Width);
    const auto wy = flare_weights(query.box[2], std::max(1, query.box[3]), FlareAxis::Height);
    strip.target.bind();
    return sprites_.flare_result(screen.target.colorTexture(), query, height, wx.data(), wy.data());
}

void GlesSpriteExecutor::set_register(unsigned context, unsigned index, uint64_t value)
{
    auto &r = contexts_[context];
    if ((kTranslateContext & (1u << index)) && r.reg[index] != value)
        translated_[context].valid = false;
    r.reg[index] = value;
    if (index == gs::REG_TEX2) {
        constexpr uint64_t mask = kClutLoadKey | (7ull << 61);
        value = (r.reg[gs::REG_TEX0] & ~mask) | (value & mask);
        r.reg[gs::REG_TEX0] = value;
    } else if (index != gs::REG_TEX0) {
        return;
    }
    if (uses_source(value))
        return;
    const auto tex = gstex::Tex0::decode(value);
    if (!tex.cld || tex.cld > 5 || !gstex::psm_indexed(tex.psm))
        return;
    if (tex.cld >= 2) {
        int &last = clutBase_[(tex.cld - 2) & 1];
        if (tex.cld >= 4 && last == static_cast<int>(tex.cbp))
            return;
        last = tex.cbp;
    }
    if (reuse_clut_load(value & kClutLoadKey, tex)) {
        if (countDraws_)
            ++drawCounts_.clutReloadSkips;
        return;
    }
    const auto info = gstex::TexClut::decode(r.gen[gs::GEN_TEXCLUT]);
    clut_.load(vram_, tex, &info);
    ++paletteGeneration_;
    if (countDraws_)
        ++drawCounts_.clutLoads;
}

void GlesSpriteExecutor::set_general_register(unsigned index, uint64_t value)
{
    if ((kTranslateGeneral & (1u << index)) && contexts_[0].gen[index] != value)
        translated_[0].valid = translated_[1].valid = false;
    contexts_[0].gen[index] = contexts_[1].gen[index] = value;
}

bool GlesSpriteExecutor::write_ad(uint32_t address, uint64_t value)
{
    address &= 0xFF;
    for (unsigned i = 0; i < gs::REG_COUNT; ++i) {
        const unsigned base = gs::kContextRegisterAddresses[i];
        if (address == base || address == base + 1) {
            set_register(address - base, i, value);
            return true;
        }
    }
    for (unsigned i = 0; i < gs::GEN_COUNT; ++i) {
        if (address == gs::kGeneralRegisterAddresses[i]) {
            set_general_register(i, value);
            return true;
        }
    }
    return false;
}

void GlesSpriteExecutor::flush(const pglr::CmdRegs &regs)
{
    // Same order as the desktop executor: contexts first, then general.
    uint32_t mask = static_cast<uint32_t>(regs.mask);
    while (mask) {
        const unsigned bit = pglr::command_bit_index(mask);
        const unsigned reg = bit & 15;
        if (reg < gs::REG_COUNT)
            set_register(bit >> 4, reg, regs.reg[reg]);
        mask &= mask - 1;
    }
    mask = static_cast<uint32_t>(regs.mask >> 32);
    while (mask) {
        const unsigned i = pglr::command_bit_index(mask);
        if (i < gs::GEN_COUNT)
            set_general_register(i, regs.gen[i]);
        mask &= mask - 1;
    }
}

bool GlesSpriteExecutor::upload(const pglr::CmdUpload &cmd)
{
    if (!vram_.blockCount())
        vram_.reset(0, gstex::GS_MEM_BLOCKS);
    if (!upload_image(vram_, cmd))
        return false;
    mark_upload(cmd);
    replacements_.transfer(cmd);
    return true;
}

bool GlesSpriteExecutor::upload_tex1(const TexSource &source)
{
    if (!vram_.blockCount())
        vram_.reset(0, gstex::GS_MEM_BLOCKS);
    const auto *uploads = source.uploads();
    uint32_t i = 0;
    while (i < source.transferCount && upload_image(vram_, uploads[i])) {
        mark_upload(uploads[i]);
        ++i;
    }
    if (i != 0) {
        if (const auto *palette = source.palette())
            replacements_.group(source.identity, source.firstBlock, *palette, uploads, i);
    }
    return i == source.transferCount;
}

bool GlesSpriteExecutor::uses_source(uint64_t tex0) const
{
    return sourceActive_ && (tex0 & kTextureKey) == sourceKey_;
}

bool GlesSpriteExecutor::texture_source(const TexSource &source)
{
    sourceActive_ = source.blocks != 0;
    sourceReady_ = false;
    if (!sourceActive_)
        return source.transferCount == 0;
    if (source.blocks > gstex::GS_MEM_BLOCKS)
        return false;
    sourceKey_ = source.tex0 & kTextureKey;
    const auto *palette = source.palette();
    sourceMasked_ = palette != nullptr;
    if (palette)
        sourcePalette_ = *palette;
    sourceVram_.reset(source.firstBlock, source.blocks);
    const auto *uploads = source.uploads();
    for (uint32_t i = 0; i < source.transferCount; ++i)
        if (!upload_image(sourceVram_, uploads[i]))
            return false;
    return true;
}

void GlesSpriteExecutor::mark_upload(const pglr::CmdUpload &cmd)
{
    textureEpochs_.mark(vram_, cmd.dpsm, cmd.dbp, cmd.dbw,
                        {uint32_t(cmd.dx), uint32_t(cmd.dy), uint32_t(cmd.w), uint32_t(cmd.h)});
}

bool GlesSpriteExecutor::reuse_clut_load(uint64_t key, const gstex::Tex0 &tex)
{
    const uint64_t epoch = textureEpochs_.generation();
    const bool sameKey = key == clutLoad_.key;
    if (sameKey && clutLoad_.epoch == epoch)
        return true;

    if (!sameKey) {
        // Only the last actual load can be reused: any other load can
        // overwrite some of these entries or change the active CLUT format.
        if (tex.csm || !vram_.blockCount() ||
            (tex.cpsm != gstex::PSMCT32 && tex.cpsm != gstex::PSMCT24 &&
             tex.cpsm != gstex::PSMCT16 && tex.cpsm != gstex::PSMCT16S)) {
            clutLoad_.key = 0;
            return false;
        }
        clutLoad_.key = key;
        // For these CSM1 formats the 16x16 / 8x2 source covers 1, 2 or 4
        // consecutive GS blocks from CBP. CSA selects the destination only.
        clutLoad_.bytes = gstex::clut_blocks(tex, false).count() * gstex::GS_BLOCK_BYTES;
    }

    // An epoch advance can be due to unrelated uploads. Compare only the
    // source blocks, with a second span if CBP is at the end of GS memory.
    clutLoad_.epoch = epoch;
    const size_t bytes = clutLoad_.bytes;
    const size_t firstBytes = std::min(bytes, size_t(gstex::GS_MEM_BLOCKS - tex.cbp) * gstex::GS_BLOCK_BYTES);
    const auto *first = vram_.block(tex.cbp);
    const auto *rest = firstBytes < bytes ? vram_.block(0) : nullptr;
    auto *saved = clutLoad_.source.data();
    if (sameKey && std::memcmp(saved, first, firstBytes) == 0 &&
        (!rest || std::memcmp(saved + firstBytes, rest, bytes - firstBytes) == 0))
        return true;

    std::memcpy(saved, first, firstBytes);
    if (rest)
        std::memcpy(saved + firstBytes, rest, bytes - firstBytes);
    return false;
}

bool GlesSpriteExecutor::same_palette(Texture &entry, const gstex::Tex0 &format)
{
    if (entry.checkedPalette == paletteGeneration_)
        return true;
    if (countDraws_)
        ++drawCounts_.paletteComparisons;
    entry.checkedPalette = paletteGeneration_;
    const auto cpsm = clut_.cpsm();
    const bool compare = entry.valid && entry.paletteFormat == cpsm;
    entry.paletteFormat = cpsm;
    return clut_.update_raw_palette(format.psm, format.csa, entry.palette, compare);
}

GlesSpriteExecutor::Texture &GlesSpriteExecutor::resident_texture(uint64_t key, size_t bytes)
{
    if (auto it = residentIndex_.find(key); it != residentIndex_.end()) {
        residentTextures_.splice(residentTextures_.begin(), residentTextures_, it->second);
        return it->second->second;
    }
    while (residentTextures_.size() >= kMaxResidentTextures || residentBytes_ + bytes > kMaxResidentBytes) {
        if (countDraws_)
            ++drawCounts_.textureEvictions;
        auto &old = residentTextures_.back();
        if (stagedTexture_ == &old.second)
            stagedTexture_ = nullptr;
        residentBytes_ -= old.second.bytes;
        drop_raw_snapshot(old.second);
        residentIndex_.erase(old.first);
        residentTextures_.pop_back();
    }
    residentTextures_.emplace_front(std::piecewise_construct, std::forward_as_tuple(key), std::tuple<>{});
    residentIndex_.emplace(key, residentTextures_.begin());
    residentBytes_ += bytes;
    auto &entry = residentTextures_.front().second;
    entry.bytes = bytes;
    return entry;
}

void GlesSpriteExecutor::unlink_raw_snapshot(Texture &entry)
{
    if (entry.rawNewer)
        entry.rawNewer->rawOlder = entry.rawOlder;
    else
        rawNewest_ = entry.rawOlder;
    if (entry.rawOlder)
        entry.rawOlder->rawNewer = entry.rawNewer;
    else
        rawOldest_ = entry.rawNewer;
    entry.rawNewer = entry.rawOlder = nullptr;
}

void GlesSpriteExecutor::touch_raw_snapshot(Texture &entry)
{
    if (rawNewest_ == &entry)
        return;
    // A linked entry other than the head always has a newer neighbor.
    if (entry.rawNewer)
        unlink_raw_snapshot(entry);
    entry.rawOlder = rawNewest_;
    if (rawNewest_)
        rawNewest_->rawNewer = &entry;
    else
        rawOldest_ = &entry;
    rawNewest_ = &entry;
}

void GlesSpriteExecutor::drop_raw_snapshot(Texture &entry)
{
    if (!entry.rawTexels)
        return;
    unlink_raw_snapshot(entry);
    residentRawBytes_ -= entry.rawBytes;
    entry.rawBytes = 0;
    entry.rawTexels.reset();
}

void GlesSpriteExecutor::texture(GlesSprites::Texture &binding, const gstex::Tex0 &format,
                                 uint64_t texa, uint64_t texclut)
{
    const uint64_t packed = format.encode() & kTextureKey;
    const auto alpha = gstex::Texa::decode(texa);
    if (uses_source(packed)) {
        auto &tex = sourceTexture_;
        if (!sourceReady_ || sourceAlpha_ != texa || sourceClut_ != texclut) {
            if (!sourceVram_.written(format.tbp0))
                return;
            const auto info = gstex::TexClut::decode(texclut);
            if (gstex::psm_indexed(format.psm))
                sourceClutBuffer_.load(sourceVram_, gstex::pgl_clut_load(format), &info);
            if (countDraws_) {
                ++drawCounts_.textureUploads;
                ++drawCounts_.sourceUploads;
            }
            sourceReady_ = tex.res.upload(sourceVram_, format, &sourceClutBuffer_, alpha, staging_);
            stagedTexture_ = sourceReady_ ? &tex : nullptr;
            if (!sourceReady_)
                return;
            tex.observed = false;
            sourceAlpha_ = texa;
            sourceClut_ = texclut;
        }
        binding.id = tex.res.id();
        if (sourceMasked_)
            replacement(binding, tex, sourceVram_, format, sourceClutBuffer_, alpha, &sourcePalette_, true);
        return;
    }
    if (!vram_.written(format.tbp0) || format.tw > 10 || format.th > 10 || !gstex::psm_valid(format.psm))
        return;
    auto &tex = resident_texture(packed, size_t(format.width()) * format.height() * 4);
    if (tex.coverage.empty())
        tex.coverage = GsTextureEpochs::capture(format);
    const uint64_t generation = textureEpochs_.generation();
    const uint64_t epoch = tex.checkedUpload == generation ? tex.content
                                                          : textureEpochs_.newest(tex.coverage, tex.content);
    const bool paletteMatch = !gstex::psm_indexed(format.psm) || same_palette(tex, format);
    const bool texelsChanged = tex.content != epoch;
    // Another pass can overwrite and then restore these GS blocks before
    // this texture is sampled again. Compare bytes before decoding/uploading.
    const bool unchanged = texelsChanged && tex.rawTexels &&
        GsTextureEpochs::matches(vram_, tex.coverage, tex.rawTexels.get());
    if (countDraws_ && unchanged)
        ++drawCounts_.unchangedTexels;
    if (!tex.valid || tex.alpha != texa || (texelsChanged && !unchanged) || !paletteMatch) {
        if (countDraws_) {
            ++drawCounts_.textureUploads;
            drawCounts_.textureMisses += !tex.valid;
            drawCounts_.changedTexels += tex.valid && tex.content != epoch;
            drawCounts_.changedTexa += tex.valid && tex.alpha != texa;
            drawCounts_.changedPalette += tex.valid && !paletteMatch;
        }
        if (stagedTexture_ == &tex)
            stagedTexture_ = nullptr;
        tex.valid = tex.res.upload(vram_, format, &clut_, alpha, staging_);
        if (!tex.valid) {
            stagedTexture_ = nullptr;
            return;
        }
        stagedTexture_ = &tex;
        tex.observed = false;
        tex.alpha = texa;
        if (!tex.rawTexels) {
            const size_t bytes = GsTextureEpochs::bytes(tex.coverage);
            if (bytes <= kMaxResidentRawBytes) {
                while (bytes > kMaxResidentRawBytes - residentRawBytes_) {
                    drop_raw_snapshot(*rawOldest_);
                    if (countDraws_)
                        ++drawCounts_.rawSnapshotEvictions;
                }
                tex.rawTexels.reset(new uint8_t[bytes]);
                tex.rawBytes = bytes;
                residentRawBytes_ += bytes;
                GsTextureEpochs::save(vram_, tex.coverage, tex.rawTexels.get());
            }
        } else if (texelsChanged && !unchanged) {
            GsTextureEpochs::save(vram_, tex.coverage, tex.rawTexels.get());
        }
    }
    if (tex.rawTexels)
        touch_raw_snapshot(tex);
    tex.content = epoch;
    tex.checkedUpload = generation;
    binding.id = tex.res.id();
    if (const auto *mask = replacements_.owner(format))
        replacement(binding, tex, vram_, format, clut_, alpha, mask, false);
}

void GlesSpriteExecutor::replacement(GlesSprites::Texture &binding, Texture &tex, const gstex::TexSpace &space,
                                     const gstex::Tex0 &format, const gstex::ClutBuffer &clut,
                                     const gstex::Texa &alpha, const android_textures::PaletteBlocks *mask,
                                     bool isolated)
{
    const auto r = gstex::decode_region(format, binding.clamp);
    if (!tex.observed || r.x != tex.region.x || r.y != tex.region.y || r.w != tex.region.w || r.h != tex.region.h) {
        const bool indexed = gstex::psm_indexed(format.psm);
        if (stagedTexture_ != &tex) {
            // The other source may now occupy the shared staging buffer. Re-read
            // CPU texels if a new clamp window needs hashing, without a GL upload.
            const auto w = format.width(), h = format.height();
            gstex::decode_tex0(space, format, &clut, alpha, 0, 0, w, h, staging_.data.get(), w);
            stagedTexture_ = &tex;
        }
        const uint32_t empty = indexed ? clut.lookup(format.psm, format.csa, 0, alpha)
                                       : gstex::expand_direct(format.psm, 0, alpha);
        tex.hash = replacements_.observe(format, r, staging_.data.get(), *mask, isolated, empty);
        tex.region = r;
        tex.observed = true;
    }
    if (tex.hash) {
        if (const GLuint replacement = replacements_.lookup(*tex.hash)) {
            binding.id = replacement;
            binding.replacement = r;
        }
    }
}

bool GlesSpriteExecutor::draw(const pglr::CmdPrim &cmd)
{
    if (cmd.n == 0)
        return true;
    const auto reject = [&](const char *reason, int vertex = -1) {
        if (report_rejection(Rejection::PrimPayload))
            pclog::write("GLES: PRIM payload rejected: %s (PRIM=0x%x n=%d flags=0x%x vertex=%d)",
                         reason, cmd.prim, cmd.n, cmd.flags, vertex);
        return false;
    };
    if (cmd.n < 0 || (cmd.flags & ~uint32_t(PGLR_HALF_HEIGHT)))
        return reject("invalid vertex count or flags");
    const auto *vertices = reinterpret_cast<const prim::GsVertex *>(&cmd + 1);
    if ((cmd.prim & 7) == prim::PRIM_SPRITE) {
        if (cmd.n & 1)
            return reject("odd sprite vertex count");
        for (int i = 0; i < cmd.n; i += 2)
            if (vertices[i].kick || !vertices[i + 1].kick)
                return reject("invalid sprite kicks", i);
    }
    return draw(cmd.prim, vertices, cmd.n);
}

void GlesSpriteExecutor::project_immediate(const prim::GsVertex *vertices, int count, gs::PrimType type,
                                          const GlesSprites::View &view, const std::array<float, 3> *stq,
                                          float texW, float texH)
{
    projected_.clear();
    immediateIndices_.clear();
    const auto convert = [&](const prim::GsVertex &v) {
        GlesSprites::Vertex projected{
            {(int(v.x) - int(view.offsetX)) / (8.0f * view.gsWidth) - 1.0f + 1.0f / view.pixelWidth,
             1.0f - (int(v.y) - int(view.offsetY)) / (8.0f * view.gsHeight) - 0.875f / view.pixelHeight,
             2.0f * prim::depthOf(v.z, view.zPsm) - 1.0f, 1.0f},
            {v.u / 16.0f, v.v / 16.0f}, v.rgba, float(v.f), 0,
        };
        if (stq) {
            // XYZ from GIF is already screen-space. Rescale homogeneous
            // position by 1/Q without changing NDC. GLES then interpolates
            // S/Q and T/Q as the GS does: interpolate ST and Q, then divide.
            const auto &[s, t, q] = stq[&v - vertices];
            const float w = 1.0f / q;
            for (auto &element : projected.xyzw)
                element *= w;
            projected.st[0] = s * texW * w;
            projected.st[1] = t * texH * w;
        }
        return projected;
    };
    const bool line = type == gs::PrimType::Line || type == gs::PrimType::LineStrip;
    if (line && lineWidth_ > 1.0f) {
        for (int i = 1; i < count; i += type == gs::PrimType::Line ? 2 : 1) {
            if (!vertices[i].kick)
                continue;
            const auto a = convert(vertices[i - 1]), b = convert(vertices[i]);
            const float dx = (b.xyzw[0] - a.xyzw[0]) * view.pixelWidth;
            const float dy = (b.xyzw[1] - a.xyzw[1]) * view.pixelHeight;
            const float length = std::sqrt(dx * dx + dy * dy);
            if (!(length > 0.0f))
                continue;
            const float weight = lineWidth_ / length;
            const float nx = dy * weight / view.pixelWidth, ny = -dx * weight / view.pixelHeight;
            const uint32_t first = projected_.size();
            const auto offset = [&](GlesSprites::Vertex v, float direction) {
                v.xyzw[0] += nx * direction;
                v.xyzw[1] += ny * direction;
                return v;
            };
            projected_.push_back(offset(a, 1));
            projected_.push_back(offset(a, -1));
            projected_.push_back(offset(b, 1));
            projected_.push_back(offset(b, -1));
            // Put the line's kicking endpoint last on both triangles.
            const uint32_t quad[]{first, first+1, first+2, first+1, first+3, first+2};
            immediateIndices_.insert(immediateIndices_.end(), quad, quad + 6);
        }
        return;
    }
    for (int i = 0; i < count; ++i)
        projected_.push_back(convert(vertices[i]));
    if (line) {
        for (int i = 1; i < count; i += type == gs::PrimType::Line ? 2 : 1) {
            if (vertices[i].kick) {
                immediateIndices_.push_back(i - 1);
                immediateIndices_.push_back(i);
            }
        }
    } else {
        for (int i = 2; i < count; i += type == gs::PrimType::Triangle ? 3 : 1) {
            if (!vertices[i].kick)
                continue;
            const uint32_t a = type == gs::PrimType::TriFan ? 0 : i - 2;
            const uint32_t b = i - 1;
            const bool flip = type == gs::PrimType::TriStrip && (i & 1);
            immediateIndices_.push_back(flip ? b : a);
            immediateIndices_.push_back(flip ? a : b);
            immediateIndices_.push_back(i);
        }
    }
}

bool GlesSpriteExecutor::draw_strip(const pglr::CmdStrip &strip)
{
    if (strip.flags & ~uint32_t(PGLR_HALF_HEIGHT))
        return false;
    if (strip.vu.prog == 0)
        return true; // VU1 drawing is disabled by the original program selector.
    if (!strip.xyz || strip.n < 3 || strip.nStrips < 0 || strip.nStrips > 64)
        return false;
    return draw(strip.prim, nullptr, strip.n, &strip);
}

bool GlesSpriteExecutor::draw_tri16(const pglr::CmdTri16 &tri16)
{
    if ((tri16.flags & ~uint32_t(PGLR_HALF_HEIGHT)) || !tri16.xyzw || tri16.nTris <= 0 ||
        tri16.nTris > INT32_MAX / 4)
        return false;
    return draw(tri16.prim, nullptr, tri16.nTris * 3, nullptr, &tri16);
}

void GlesSpriteExecutor::model_written(const void *model)
{
    models_.erase(model);
}

void GlesSpriteExecutor::model_loaded(const void *model)
{
    if (!model)
        return;
    model_written(model);
    const auto &src = *static_cast<const VifModel *>(model);
    auto &loaded = models_[model];
    loaded.used = submission_;
    loaded.parts.resize(src.nParts);
    for (int i = 0; i < src.nParts; ++i) {
        const auto &part = src.part[i];
        auto &cache = loaded.parts[i];
        cache.data = part.data;
        cache.qwc = part.qwc;
        cache.tex = part.tex;
        cache.mode = src.mode;
        cache.decoded = decode_part(src, i, {}, cache.mesh);
    }
}

void GlesSpriteExecutor::modelset_loaded(const void *const *packets, int count)
{
    // The GS's quantized depth ties the coincident lamp passes. Identify
    // exact coincident geometry in packet order, including reordered vertices.
    std::map<Triangle, unsigned> drawn;
    std::unordered_set<const void *> seen;
    for (int i = 0; packets && i < count; ++i) {
        if (!packets[i] || !seen.insert(packets[i]).second)
            continue;
        auto found = models_.find(packets[i]);
        if (found == models_.end() || found->second.registeredSet) {
            model_loaded(packets[i]);
            found = models_.find(packets[i]);
        }
        auto &model = found->second;
        model.registeredSet = true;
        unsigned layer = 0;
        bool coversEarlier = false, allCoincident = true;
        const auto triangles = [&](auto add) {
            for (const auto &part : model.parts) {
                if (!part.decoded || (part.mesh.attribs & gt3vif::ATTR_MORPH))
                    continue;
                for (const auto &batch : part.mesh.batches)
                    for (uint32_t k = batch.firstIndex; k < batch.firstIndex + batch.indexCount; k += 3)
                        add(triangle_key(part.mesh, batch, k));
            }
        };
        triangles([&](const Triangle &key) {
            const auto under = drawn.find(key);
            allCoincident &= under != drawn.end();
            if (under != drawn.end()) {
                coversEarlier = true;
                layer = std::max(layer, under->second + 1);
            }
        });
        model.overlay = coversEarlier && allCoincident ? layer : 0;
        triangles([&](const Triangle &key) {
            auto &stored = drawn[key];
            stored = std::max(stored, model.overlay);
        });
    }
}

bool GlesSpriteExecutor::draw_model(const pglr::CmdModel &cmd)
{
    const auto &part = cmd.part;
    if (!cmd.vu.prog)
        return true;
    const auto reject = [&](Rejection cause, const char *reason, int detail = 0, int expected = 0) {
        if (report_rejection(cause))
            pclog::write("GLES: model rejected: %s (model=%p part=%d prog=0x%x light=0x%x qwords=%d flags=0x%x "
                         "detail=%d expected=%d)", reason, part.model, part.part, cmd.vu.prog, part.lightProg,
                         part.lightQwords, cmd.flags, detail, expected);
        return false;
    };
    if (!part.model || (cmd.flags & ~uint32_t(PGLR_HALF_HEIGHT)))
        return reject(Rejection::ModelPayload, "missing model or invalid flags");
    const auto &model = *static_cast<const VifModel *>(part.model);
    if (part.part < 0 || part.part >= model.nParts)
        return reject(Rejection::ModelPart, "part index out of range", part.part, model.nParts);
    if (gt3vif::modeFormat(model.mode) > gt3vif::FMT_FIXED16)
        return reject(Rejection::ModelPart, "unsupported mode", model.mode);
    const auto program = lighting(part.lightProg);
    if (!program || part.lightQwords < program->qwords)
        return reject(Rejection::ModelLighting, program ? "incomplete lighting block" : "unknown lighting program",
                      part.lightQwords, program ? program->qwords : 0);
    float flare = 255;
    GlesSprites::FlareSample flareSample;
    if (program->mode == Light::Flare) {
        if (part.flareStripH > 0) {
            const auto strip = targets_.find(part.flareStripBlock);
            const int row = part.flareQ >> 6;
            if (part.flareQ < 0 || row >= part.flareStripH || strip == targets_.end())
                return true;
            const auto &stripFrame = strip->second;
            if (!stripFrame.declared || stripFrame.needsClear || stripFrame.target.width() != 64 ||
                row >= stripFrame.target.height())
                return true;
            flareSample = {stripFrame.target.colorTexture(), part.flareQ & 63, stripFrame.target.height() - 1 - row};
        } else {
            if (!part.flareResults || part.flareIndex >= 4)
                return reject(Rejection::ModelFlare, "missing flare results or invalid index", part.flareIndex, 4);
            flare = part.flareResults[part.flareIndex] & 255;
            if (!flare)
                return true;
        }
    }
    const auto &src = model.part[part.part];
    auto &loaded = models_[part.model];
    loaded.used = submission_;
    const gt3vif::Mesh *mesh;
    ModelPart *resident = nullptr;
    if (part.preXyz && part.preXyzCount > 0) {
        gt3vif::DecodeOptions options;
        options.preXyz = part.preXyz;
        options.preXyzCount = part.preXyzCount;
        if (!decode_part(model, part.part, options, transientModel_))
            return reject(Rejection::ModelDecode, "pre-XYZ packet decode failed", src.qwc, part.preXyzCount);
        mesh = &transientModel_;
    } else {
        if (loaded.parts.size() != model.nParts)
            loaded.parts.resize(model.nParts);
        auto &cache = loaded.parts[part.part];
        if (cache.data != src.data || cache.qwc != src.qwc || cache.tex != src.tex || cache.mode != model.mode) {
            cache.geometry.reset();
            cache.geometryAttempted = false;
            cache.data = src.data;
            cache.qwc = src.qwc;
            cache.tex = src.tex;
            cache.mode = model.mode;
            cache.decoded = decode_part(model, part.part, {}, cache.mesh);
        }
        if (!cache.decoded)
            return reject(Rejection::ModelDecode, "cached packet decode failed", src.qwc, model.mode);
        mesh = &cache.mesh;
        resident = &cache;
    }
    for (const auto &batch : mesh->batches) {
        if (batch.flags & (gt3vif::BATCH_BAD_REGS | gt3vif::BATCH_NO_PRE | gt3vif::BATCH_TOO_MANY |
                           gt3vif::BATCH_NOT_TRIANGLES | gt3vif::BATCH_BROKEN_FORMAT)) {
            if (report_rejection(Rejection::ModelBatch))
                pclog::write("GLES: unsupported VIF model %p mode 0x%x part %d batch flags 0x%x (PRIM 0x%x)",
                             part.model, model.mode, part.part, batch.flags, batch.prim);
            return false;
        }
        if (!batch.indexCount)
            continue;
        const uint32_t bits = (batch.prim & ~part.primMask) | (part.primAttr & part.primMask);
        const ModelBatch drawBatch{cmd, *mesh, batch, loaded.overlay, flare, flareSample, resident};
        if (!draw(bits, nullptr, batch.vertexCount, nullptr, nullptr, &drawBatch))
            return false;
    }
    return true;
}

bool GlesSpriteExecutor::draw(uint32_t bits, const prim::GsVertex *vertices, int count,
                             const pglr::CmdStrip *strip, const pglr::CmdTri16 *tri16, const ModelBatch *model,
                             const std::array<float, 3> *stq)
{
    uint64_t phase = countDraws_ ? trace_clock() : 0;
    const auto timed = [&](uint64_t &total) {
        if (countDraws_) {
            const uint64_t now = trace_clock();
            total += now - phase;
            phase = now;
        }
    };
    const unsigned context = (bits & prim::PRIM_CTXT) != 0;
    const auto &r = contexts_[context];
    auto &translated = translated_[context];
    if (!translated.valid || translated.prim != bits) {
        translated.state = gs::translate(r, bits);
        translated.prim = bits;
        translated.valid = true;
        if (countDraws_)
            ++drawCounts_.translations;
    } else if (countDraws_) {
        ++drawCounts_.translationHits;
    }
    const auto &state = translated.state;
    const auto reject = [&](Rejection cause, const char *reason, uint32_t value = 0, uint32_t expected = 0) {
        if (report_rejection(cause)) {
            const auto *part = model ? &model->command.part : nullptr;
            pclog::write("GLES: draw rejected: %s (value=0x%x expected=0x%x) submit=%llu section=%d "
                         "model=%p part=%d light=0x%x PRIM=0x%x n=%d FRAME=%llx ZBUF=%llx TEST=%llx TEX0=%llx TEX1=%llx",
                         reason, value, expected, static_cast<unsigned long long>(submission_), section_,
                         part ? part->model : nullptr, part ? part->part : -1, part ? part->lightProg : 0,
                         bits, count, static_cast<unsigned long long>(r.reg[gs::REG_FRAME]),
                         static_cast<unsigned long long>(r.reg[gs::REG_ZBUF]),
                         static_cast<unsigned long long>(r.reg[gs::REG_TEST]),
                         static_cast<unsigned long long>(r.reg[gs::REG_TEX0]),
                         static_cast<unsigned long long>(r.reg[gs::REG_TEX1]));
        }
        return false;
    };
    constexpr uint16_t shaderFlags = gs::INEXACT_BLEND_FORM | gs::INEXACT_BLEND_FIX | gs::INEXACT_BLEND_AD |
        gs::INEXACT_FRAME_16 | gs::INEXACT_FBMSK | gs::INEXACT_PABE;
    const bool vu1 = strip || tri16 || model;
    const auto type = state.prim.type;
    const bool line = type == gs::PrimType::Line || type == gs::PrimType::LineStrip;
    const bool triangle = type == gs::PrimType::Triangle || type == gs::PrimType::TriStrip || type == gs::PrimType::TriFan;
    const bool immediate = !vu1 && (line || triangle);
    const bool projected = vu1 || immediate;
    const bool validType = model ? triangle : strip ? type == gs::PrimType::TriStrip : tri16
        ? type == gs::PrimType::Triangle : immediate || type == gs::PrimType::Sprite;
    // Like the desktop renderer, rasterize AA1 geometry without GS coverage alpha.
    // Rejecting it would discard the whole frame (the Arcade car chooser uses it).
    const uint16_t unsupported = state.inexact & ~(shaderFlags | gs::INEXACT_AA1);
    if (!validType || (state.fog && !projected) || unsupported)
        return reject(Rejection::GsState, !validType ? "unsupported primitive type" : state.fog && !projected
                      ? "fog on an unprojected sprite" : "unsupported GS flags", unsupported);
    const auto reg = gs::decodeFrame(r.reg[gs::REG_FRAME]);
    const auto frameBlock = reg.fbp * gstex::GS_PAGE_BLOCKS;
    auto it = targets_.find(frameBlock);
    if (it == targets_.end())
        return reject(Rejection::MissingTarget, "frame target missing (block)", frameBlock);
    Frame &frame = it->second;
    if (!frame.declared || reg.psm != frame.psm)
        return reject(Rejection::TargetFormat, frame.declared ? "frame PSM mismatch (register/target)"
                      : "frame target not declared (register/target PSM)", reg.psm, frame.psm);
    const auto *flare = model && model->flareSample.texture ? &model->flareSample : nullptr;
    if (flare && frameBlock == model->command.part.flareStripBlock)
        return reject(Rejection::FlareFeedback, "flare sampling its own target (block)", frameBlock);
    const bool environment = model && environment_pass(model->command.part.lightProg);
    const int reflectionLimit = environment && frame.width >= 512 ? reflectionLimit_ : 0;
    // Even with reflections off, retain the map's identity if the game
    // binds it, so its clear and blur can stay at GS size next frame.
    if (reflectionLimit > std::max(frame.width, frame.height)) {
        if (state.prim.tme) {
            const auto format = gstex::Tex0::decode(r.reg[gs::REG_TEX0]);
            if (const auto *source = color_source(format))
                note_environment_source(format.tbp0, *source);
        }
        timed(drawCounts_.setupNs);
        return true;
    }
    if (gstex::psm_depth(frame.psm)) {
        timed(drawCounts_.setupNs);
        if (!projected && copy_depth(frame, frameBlock, state, r, vertices, count))
            return true;
        return reject(Rejection::DepthCopy, projected ? "projected draw to a depth frame" : "depth copy rejected",
                      frameBlock, frame.psm);
    }
    if (state.scanmask >= 2 && frame.width <= 64)
        use_gs_resolution(frame); // The wheel effect composites individual GS rows.
    if (!prepare(frame))
        return reject(Rejection::PrepareTarget, "frame target allocation failed (block)", frameBlock);
    if (section_ == PGLR_SEC_SCENE && frame.width == 640 && frame.height == 448 && frame.psm == gs::PSMCT32) {
        const Extent size{frame.target.width(), frame.target.height()};
        if (size.width != loggedScene_.width || size.height != loggedScene_.height) {
            loggedScene_ = size;
            pclog::write("GLES: race scene target %dx%d (GS %dx%d, RenderScale %d%%)",
                         size.width, size.height, frame.width, frame.height, renderScale_);
        }
    }
    // The game disables testing as ALWAYS + no Z writes, but keeps TEST.ZTE
    // set. Such draws must not resize or bind the shared scene depth buffer.
    const bool needsDepth = state.depthTest && (state.depthFunc != gs::Compare::Always || state.depthWrite);
    Depth *zbuffer = nullptr;
    if (needsDepth) {
        const uint32_t z = gs::decodeZbuf(r.reg[gs::REG_ZBUF]).zbp * gstex::GS_PAGE_BLOCKS;
        zbuffer = depth(z, state.zpsm, frame.width, frame.height, frame.target.width(), frame.target.height());
        if (!zbuffer)
            return reject(Rejection::DepthTarget, "depth allocation failed (block/PSM)", z, state.zpsm);
    }

    const GlesSprites::View view{state.offset.ofx, state.offset.ofy, float(frame.width), float(frame.height),
                                 frame.target.width(), frame.target.height(), state.zpsm, designX_, designY_};
    static const bool modelCulling = [] {
        char value[PROP_VALUE_MAX]{};
        return __system_property_get("debug.gt3.model_culling", value) == 0 || std::strcmp(value, "0") != 0;
    }();
    if (modelCulling && model && !environment && !flare && model->batch.hasBounds &&
        (model->command.vu.prog == 0x320 || model->command.vu.prog == 0x32a ||
         model->command.vu.prog == 0x334 || model->command.vu.prog == 0x33e ||
         model->command.vu.prog == 0x348 || model->command.vu.prog == 0x352) &&
        (!(model->mesh.attribs & gt3vif::ATTR_MORPH) ||
         (model->command.part.morphWeight >= 0 && model->command.part.morphWeight <= 1)) &&
        outside_view(model->batch, model->command.vu, model_projection(model->command.vu, view))) {
        if (countDraws_)
            ++drawCounts_.offscreen;
        timed(drawCounts_.setupNs);
        return true;
    }

    timed(drawCounts_.setupNs);
    GlesSprites::Texture input{};
    const GlesSprites::Texture *sampling = nullptr;
    float texW = 1, texH = 1;
    bool depthOnlySelfRead = false;
    if (state.prim.tme) {
        const auto format = gstex::Tex0::decode(r.reg[gs::REG_TEX0]);
        const auto filter = gstex::Tex1::decode(r.reg[gs::REG_TEX1]);
        if (state.prim.fst == vu1 && !stq)
            return reject(Rejection::TextureCoordinates, "unsupported UV/STQ mode (FST/VU1)", state.prim.fst, vu1);
        if (!model && filter.mxl)
            return reject(Rejection::TextureCoordinates, "unsupported mipmapping (MXL)", filter.mxl);
        input = {0, gstex::Clamp::decode(r.reg[gs::REG_CLAMP]), format.tfx, format.tcc != 0,
                 (bits & prim::PRIM_FULL_COLOR) != 0, filter.mmag != 0};
        input.minFilter = filter.mmin == 1 || filter.mmin == 4 || filter.mmin == 5;
        if (gstex::psm_depth(format.psm)) {
            const auto found = depths_.find(format.tbp0);
            if (found == depths_.end())
                return reject(Rejection::DepthSource, "depth source missing (TBP/PSM)", format.tbp0, format.psm);
            auto &source = found->second;
            input.id = source.target.depthTexture();
            input.sourceW = source.width;
            input.sourceH = source.height;
            if (&source == zbuffer) {
                const GlesRenderTarget::Rect area{0, 0, source.target.width(), source.target.height()};
                if (!resize_target(depthFeedback_, area.right, area.top))
                    return reject(Rejection::DepthFeedback, "depth feedback allocation failed (TBP)", format.tbp0);
                glDisable(GL_SCISSOR_TEST);
                source.target.blit(depthFeedback_.framebuffer(), area, area, GL_NEAREST);
                input.id = depthFeedback_.depthTexture();
            }
        } else if (auto *source = color_source(format)) {
            if (environment) {
                note_environment_source(format.tbp0, *source);
                // A self-read keeps its attachment sizes for this draw.
                if (source != &frame)
                    set_environment_size(format.tbp0, *source);
            }
            if (!prepare(*source))
                return reject(Rejection::PrepareSource, "color source allocation failed (TBP)", format.tbp0);
            input.id = source->target.colorTexture();
            input.sourceW = source->width;
            input.sourceH = source->height;
            if (source == &frame) {
                if (!projected && input.id && zbuffer && depth_only_passes(state)) {
                    const auto &target = zbuffer->target;
                    if (target.format() == GlesRenderTarget::Format::Depth &&
                        target.framebuffer() && target.depthTexture() &&
                        target.width() == view.pixelWidth && target.height() == view.pixelHeight) {
                        static const bool enabled = [] {
                            char value[PROP_VALUE_MAX]{};
                            return __system_property_get("debug.gt3.depth_only_self_read", value) == 0 ||
                                   std::strcmp(value, "0") != 0;
                        }();
                        depthOnlySelfRead = enabled;
                    }
                }
                if (!depthOnlySelfRead) {
                    if (countDraws_)
                        ++drawCounts_.textureSnapshots;
                    if (!snapshot(*source))
                        return reject(Rejection::ColorFeedback, "color feedback allocation failed (TBP)", format.tbp0);
                    input.id = feedback_.colorTexture();
                }
            }
        }
        if (!input.id)
            texture(input, format, r.gen[gs::GEN_TEXA], r.gen[gs::GEN_TEXCLUT]);
        if (!input.id) {
            const bool isolated = uses_source(r.reg[gs::REG_TEX0]);
            const auto &space = isolated ? sourceVram_ : vram_;
            const auto &palette = isolated ? sourceClutBuffer_ : clut_;
            const char *reason = !gstex::psm_valid(format.psm) || format.tw > 10 || format.th > 10
                ? "unsupported texture format or size" : !space.written(format.tbp0)
                ? (isolated ? "unwritten Tex1 source" : "unwritten VRAM texture")
                : gstex::psm_indexed(format.psm) && !palette.loaded() ? "indexed texture has no CLUT"
                : (isolated ? "Tex1 source upload failed" : "VRAM texture upload failed");
            return reject(Rejection::TextureSource, reason, format.tbp0, format.psm);
        }
        input.psm = format.psm;
        input.texa = gstex::Texa::decode(r.gen[gs::GEN_TEXA]);
        input.texW = format.width();
        input.texH = format.height();
        if (vu1 && !state.prim.fst && !input.sourceW)
            input.anisotropy = anisotropy_;
        sampling = &input;
        texW = format.width();
        texH = format.height();
    }
    timed(drawCounts_.bindingNs);
    if (depthOnlySelfRead) {
        // Write the same depth texture without attaching the sampled frame color.
        zbuffer->target.bind();
    } else if (zbuffer) {
        frame.target.bind_depth(zbuffer->target.depthTexture());
    } else {
        // With depth testing off the attachment is unused. Keep it
        // resident unless this draw samples it, to avoid a tile store/load
        // when the next draw re-enables depth on the same scene target.
        if (input.sourceW && gstex::psm_depth(input.psm))
            frame.target.detach_depth(input.id);
        frame.target.bind();
    }
    const bool frame16 = frame.psm == gs::PSMCT16 || frame.psm == gs::PSMCT16S;
    // With no color writes or DATE, blend, PABE and FBMSK only affect unused
    // color output after the shader's source-alpha discard.
    const bool blendColor = !depthOnlySelfRead && state.prim.abe;
    const bool pabe = (state.inexact & gs::INEXACT_PABE) != 0;
    const uint32_t mask = !depthOnlySelfRead && (state.inexact & gs::INEXACT_FBMSK) ? state.fbmsk : 0;
    const bool shaderBlend = blendColor && (pabe || frame16 || mask || !blend(state.blend));
    if (!blendColor)
        glDisable(GL_BLEND);
    const bool readsDestination = shaderBlend || state.date || mask;
    const bool capture = readsDestination && !sprites_.framebuffer_fetch();
    if (shaderBlend)
        glDisable(GL_BLEND);
    const auto equation = readsDestination ? gs::decodeAlpha(r.reg[gs::REG_ALPHA]) : gs::Alpha{};
    const auto destination = [&](int x, int y) {
        return GlesSprites::Blend{equation, x, y, reg.psm == gs::PSMCT24, shaderBlend,
                                  state.date ? int(state.datm) : -1, mask, pabe};
    };
    const auto fetchedBlend = destination(0, 0);
    const auto *nativeBlend = readsDestination && !capture ? &fetchedBlend : nullptr;
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_SCISSOR_TEST);
    const auto bounds = state.scissor;
    const auto scaleX = [&frame](int x) { return std::clamp(x, 0, frame.width) * frame.target.width() / frame.width; };
    const auto scaleY = [&frame](int y) { return std::clamp(y, 0, frame.height) * frame.target.height() / frame.height; };
    const int left = scaleX(bounds.x0), right = scaleX(bounds.x1 + 1);
    const int top = scaleY(bounds.y0), bottom = scaleY(bounds.y1 + 1);
    glScissor(left, frame.target.height() - bottom, std::max(0, right - left), std::max(0, bottom - top));
    if (needsDepth) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(kCompare[static_cast<unsigned>(state.depthFunc)]);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
    const auto passState = [&](const gs::Pass &pass) {
        if (writeMasks_.depth != pass.depthWrite) {
            glDepthMask(pass.depthWrite);
            writeMasks_.depth = pass.depthWrite;
            if (countDraws_)
                ++drawCounts_.depthMaskUpdates;
        }
        if (writeMasks_.color != pass.writeMask) {
            glColorMask((pass.writeMask & gs::WRITE_R) != 0, (pass.writeMask & gs::WRITE_G) != 0,
                        (pass.writeMask & gs::WRITE_B) != 0, (pass.writeMask & gs::WRITE_A) != 0);
            writeMasks_.color = pass.writeMask;
            if (countDraws_)
                ++drawCounts_.colorMaskUpdates;
        }
        return GlesSprites::Alpha{pass.gate, state.alphaFunc, state.aref, state.fba, frame16,
                                  state.scanmask, float(frame.target.height()) / frame.height,
                                  float(frame.target.height())};
    };
    const auto countDrawCalls = [&](const GlesSprites::Blend *b, const gs::Pass *passes, unsigned calls) {
        auto &p = drawCounts_;
        p.calls += calls;
        if (state.passCount == 2)
            p.twoPassCalls += calls;
        if (!b)
            return;
        if (!capture)
            p.fetchCalls += calls;
        p.framebufferReadCalls += calls;
        const bool date = b->date >= 0;
        const bool partialMask = b->fbmask != 0;
        p.dateCalls += date ? calls : 0;
        p.partialMaskCalls += partialMask ? calls : 0;
        if (!b->enabled)
            return;
        p.shaderBlendCalls += calls;
        if (!date && !partialMask)
            p.blendWithoutDateOrMaskCalls += calls;
        if (b->equation.c == 0) {
            p.blendAsCalls += calls;
            if (state.aref == 128) {
                // EQUAL on the passing gate or NOTEQUAL on the failing gate
                // admits only As=128. The shader tests this before blend and FBA.
                const auto exactGate = state.alphaFunc == gs::Compare::Equal ? gs::AlphaGate::Pass
                    : state.alphaFunc == gs::Compare::NotEqual ? gs::AlphaGate::Fail : gs::AlphaGate::None;
                if (exactGate != gs::AlphaGate::None) {
                    p.blendAs128Calls += passes[0].gate == exactGate;
                    if (calls == 2)
                        p.blendAs128Calls += passes[1].gate == exactGate;
                }
            }
        } else if (b->equation.c == 1) {
            p.blendAdCalls += calls;
        } else {
            p.blendFixCalls += calls; // The shader uses FIX for C selectors other than 0 and 1.
        }
    };
    if (countDraws_) {
        ++drawCounts_.batches;
        if (model)
            drawCounts_.modelVertices += count;
    }
    timed(drawCounts_.rasterNs);
    uint32_t program = 0;
    std::optional<GlesSprites::ModelDraw> residentDraw;
    if (vu1 && state.passCount) {
        const auto &vu = strip ? strip->vu : tri16 ? tri16->vu : model->command.vu;
        if (!vu.prog)
            return true;
        program = vu.prog >= 0x33e ? vu.prog - 0x33e : vu.prog - 0x320;
        if (program != 0 && program != 0xa && program != 0x14)
            return reject(Rejection::VuProgram, "unsupported VU1 draw program", vu.prog, program);
        const auto light = model ? *lighting(model->command.part.lightProg) : Lighting{Light::Unlit};
        const auto format = model ? gt3vif::modeFormat(model->mesh.mode) : gt3vif::FMT_FLOAT;
        // Keep the CPU vertices when they are needed for bounds or when the
        // model's positions are supplied by the current frame's VIF unpack.
        static const bool residentEnabled = [] {
            char value[PROP_VALUE_MAX]{};
            return __system_property_get("debug.gt3.resident_geometry", value) == 0 || std::strcmp(value, "0") != 0;
        }();
        if (residentEnabled && !capture && !reflectionLimit && model && model->cache && light.mode != Light::Flare) {
            auto &cache = *model->cache;
            if (!cache.geometryAttempted) {
                cache.geometryAttempted = true;
                sprites_.load_model_geometry(cache.geometry, model->mesh);
            }
            if (cache.geometry) {
                using ShaderLight = GlesSprites::ModelLight;
                constexpr ShaderLight modes[]{ShaderLight::Unlit, ShaderLight::Diffuse, ShaderLight::Spec2,
                                              ShaderLight::Spec4, ShaderLight::Local, ShaderLight::EnvSphere,
                                              ShaderLight::EnvPanorama, ShaderLight::Constant};
                residentDraw.emplace(GlesSprites::ModelDraw{cache.geometry, vu, model->command.part, view,
                                     modes[static_cast<unsigned>(light.mode)], light.exponent, format,
                                     texW, texH, float(model->overlay)});
                if (countDraws_)
                    drawCounts_.residentVertices += count;
            }
        }
        if (!residentDraw) {
            projected_.resize(count);
            const auto [sx, sy, cx, cy] = model_projection(vu, view);
            const float sz = 2.0f * prim::depthOf(1, view.zPsm);
            ProjectedBounds reflectionBounds;
            bool checkReflection = reflectionLimit > 0;
            for (int i = 0; i < count; ++i) {
                auto &v = projected_[i];
                float p[3];
                v.hide = 0;
                if (model) {
                    v.rgba = model_vertex(model->mesh.vertices[model->batch.firstVertex + i],
                                          model->command.part, format, light, model->flare, p, v);
                    v.st[0] *= texW;
                    v.st[1] *= texH;
                } else if (strip) {
                    for (int j = 0; j < 3; ++j)
                        p[j] = strip->xyz[3 * i + j];
                } else {
                    for (int j = 0; j < 3; ++j)
                        p[j] = tri16->xyzw[4 * i + j];
                }
                float clip[4];
                for (unsigned j = 0; j < 4; ++j)
                    clip[j] = p[0] * vu.m[j] + p[1] * vu.m[j + 4] + p[2] * vu.m[j + 8] + vu.m[j + 12];
                const float w = clip[3];
                v.xyzw[0] = clip[0] * sx + w * cx;
                v.xyzw[1] = clip[1] * sy + w * cy;
                const float gsZ = vu.projZ[2] != 0 ? vu.projZ[1] + vu.projZ[0] * w : clip[2];
                const float bias = model ? float(model->overlay) : 0;
                v.xyzw[2] = (gsZ * vu.viewScale[2] + w * (vu.viewCenter[2] + bias)) * sz - w;
                v.xyzw[3] = w;
                if (checkReflection)
                    checkReflection = reflectionBounds.include(v);
                v.fog = state.fog && w != 0
                    ? std::clamp(vu.viewCenter[3] + vu.viewScale[3] * std::min(w, vu.limits[3]) / w, 0.0f, 255.0f)
                    : 255.0f;
                if (strip) {
                    v.st[0] = strip->st ? strip->st[2 * i] * texW : 0;
                    v.st[1] = strip->st ? strip->st[2 * i + 1] * texH : 0;
                    v.rgba = strip->rgba ? strip->rgba[i] : strip->constRgba;
                } else if (tri16) {
                    v.st[0] = tri16->st ? tri16->st[2 * i] * (texW * (1.0f / 4096.0f)) : 0;
                    v.st[1] = tri16->st ? tri16->st[2 * i + 1] * (texH * (1.0f / 4096.0f)) : 0;
                    v.rgba = tri16->rgba ? tri16->rgba[i] : 0x80808080;
                }
            }
            // If a vertex crosses the eye, keep the pass; the rasterizer clips it.
            if (checkReflection) {
                const auto &area = reflectionBounds;
                const float x0 = bounds.x0, x1 = std::min(frame.width, bounds.x1 + 1);
                const float y0 = bounds.y0, y1 = std::min(frame.height, bounds.y1 + 1);
                const float w = std::min(x1, area.pixel(area.right, frame.width)) -
                                std::max(x0, area.pixel(area.left, frame.width));
                const float h = std::min(y1, area.pixel(-area.bottom, frame.height)) -
                                std::max(y0, area.pixel(-area.top, frame.height));
                if (w < reflectionLimit && h < reflectionLimit)
                    return true;
            }
        }
        if (program) {
            glEnable(GL_CULL_FACE);
            const bool mirror = (vu.viewScale[0] < 0) != (vu.viewScale[1] > 0);
            glCullFace((program == 0xa) != mirror ? GL_BACK : GL_FRONT);
            glFrontFace(GL_CCW);
        }
    } else if (immediate && state.passCount) {
        project_immediate(vertices, count, type, view, stq, texW, texH);
    }
    if (!program)
        glDisable(GL_CULL_FACE);
    if (projected && state.passCount) {
        const auto *indices = model ? model->mesh.indices.data() + model->batch.firstIndex
            : immediate ? immediateIndices_.data() : nullptr;
        const int indexCount = model ? model->batch.indexCount : immediate ? immediateIndices_.size() : 0;
        const size_t vertexCount = projected_.size();
        const bool indexed = model || immediate;
        if (indexed && !indexCount)
            return true;
        if (!residentDraw) {
            sprites_.load_triangles(projected_.data(), vertexCount, indices, indexCount);
            if (countDraws_ && indexed)
                ++drawCounts_.indexedUploads;
        }
        timed(drawCounts_.verticesNs);
        const int height = frame.target.height();
        const int glBottom = height - bottom, glTop = height - top;
        const bool thinLine = line && lineWidth_ <= 1.0f;
        const GLenum mode = strip ? GL_TRIANGLE_STRIP : thinLine ? GL_LINES : GL_TRIANGLES;
        const int primitiveSize = thinLine ? 2 : line ? 6 : 3;
        const auto render = [&](int first, int n, const GlesSprites::Blend *b) {
            if (countDraws_)
                countDrawCalls(b, state.pass, state.passCount);
            const int offset = residentDraw ? model->batch.firstIndex + first : first;
            for (unsigned p = 0; p < state.passCount; ++p)
                sprites_.draw_triangles(mode, offset, n, state.prim.iip, sampling, passState(state.pass[p]), b,
                                        indexed, state.fog ? &state.fogColor : nullptr, flare,
                                        residentDraw ? &*residentDraw : nullptr);
        };
        const int groups = strip && strip->nStrips ? strip->nStrips : 1;
        const int elementCount = indexed ? indexCount : count;
        for (int g = 0, first = 0; g < groups && first < elementCount; ++g) {
            const int n = strip && strip->nStrips ? std::min<int>(strip->lengths[g], count - first) : elementCount;
            if (!capture && state.passCount == 1) {
                if (n >= primitiveSize)
                    render(first, n, nativeBlend);
            } else {
                for (int i = 0; i + primitiveSize <= n; i += strip ? 1 : primitiveSize) {
                    if (program && strip)
                        glFrontFace(i & 1 ? GL_CW : GL_CCW);
                    if (!capture) {
                        render(first + i, primitiveSize, nativeBlend);
                        continue;
                    }
                    ProjectedBounds area;
                    bool valid = true;
                    for (int j = 0; j != primitiveSize; ++j) {
                        const auto &v = projected_[indices ? indices[first + i + j] : first + i + j];
                        if (!area.include(v)) {
                            valid = false;
                            break;
                        }
                    }
                    const int width = frame.target.width();
                    float x0 = valid ? area.pixel(area.left, width) : left;
                    float x1 = valid ? area.pixel(area.right, width) : right;
                    float y0 = valid ? area.pixel(area.bottom, height) : glBottom;
                    float y1 = valid ? area.pixel(area.top, height) : glTop;
                    if (thinLine) {
                        --x0; ++x1; --y0; ++y1;
                    }
                    const int l = static_cast<int>(std::floor(std::clamp<float>(x0, left, right)));
                    const int r = static_cast<int>(std::ceil(std::clamp<float>(x1, left, right)));
                    const int b = static_cast<int>(std::floor(std::clamp<float>(y0, glBottom, glTop)));
                    const int t = static_cast<int>(std::ceil(std::clamp<float>(y1, glBottom, glTop)));
                    if (r <= l || t <= b)
                        continue;
                    sprites_.capture(l, b, r - l, t - b);
                    if (countDraws_)
                        ++drawCounts_.captures;
                    const auto blend = destination(l, b);
                    render(first + i, primitiveSize, &blend);
                }
            }
            first += n;
        }
        timed(drawCounts_.submitNs);
        return true;
    }
    if (projected)
        return true;
    timed(drawCounts_.verticesNs);
    const auto drawPass = [&](const gs::Pass &pass, const prim::GsVertex *pairs, GLsizei count,
                              const GlesSprites::Blend *blend = nullptr) {
        if (countDraws_)
            countDrawCalls(blend, &pass, 1);
        const auto alpha = passState(pass);
        sprites_.draw(pairs, count, view, sampling, &alpha, blend);
    };
    if (capture && state.passCount) {
        const float sx = float(frame.target.width()) / frame.width / 16.0f;
        const float sy = float(frame.target.height()) / frame.height / 16.0f;
        for (int i = 0; i < count; i += 2) {
            const auto &a = vertices[i];
            const auto &b = vertices[i + 1];
            // Match the vertex shader's leading-edge bias. Floor/ceil
            // enclose any fragments even at fractional render scales.
            const int x0 = std::max(left, int(std::floor((int(std::min(a.x, b.x)) - int(view.offsetX)) * sx + 0.5f)));
            const int x1 = std::min(right, int(std::ceil((int(std::max(a.x, b.x)) - int(view.offsetX)) * sx + 0.5f)));
            const int y0 = std::max(top, int(std::floor((int(std::min(a.y, b.y)) - int(view.offsetY)) * sy + 0.4375f)));
            const int y1 = std::min(bottom, int(std::ceil((int(std::max(a.y, b.y)) - int(view.offsetY)) * sy + 0.4375f)));
            if (x1 <= x0 || y1 <= y0)
                continue;
            const int glBottom = frame.target.height() - y1;
            sprites_.capture(x0, glBottom, x1 - x0, y1 - y0);
            if (countDraws_)
                ++drawCounts_.captures;
            const auto blend = destination(x0, glBottom);
            for (unsigned p = 0; p < state.passCount; ++p)
                drawPass(state.pass[p], vertices + i, 1, &blend);
        }
    } else if (state.passCount == 1) {
        drawPass(state.pass[0], vertices, count / 2, nativeBlend);
    } else if (state.passCount == 2) {
        // Preserve GS draw order when pass and fail sprites overlap.
        for (int i = 0; i < count; i += 2) {
            drawPass(state.pass[0], vertices + i, 1, nativeBlend);
            drawPass(state.pass[1], vertices + i, 1, nativeBlend);
        }
    }
    timed(drawCounts_.submitNs);
    return true;
}

bool GlesSpriteExecutor::blit_display(uint32_t frameBlock, uint32_t psm, int x, int y, int w, int h,
                                     GlesRenderTarget::Rect output, GlesRenderTarget::Rect &source)
{
    const auto it = targets_.find(frameBlock);
    if (it == targets_.end())
        return false;
    const Frame &frame = it->second;
    if (frame.needsClear || frame.psm != psm || x < 0 || y < 0 || w <= 0 || h <= 0 ||
        x > frame.width || y > frame.height || w > frame.width - x || h > frame.height - y)
        return false;
    const auto sx = [&frame](int n) { return int(std::lround(double(n) * frame.target.width() / frame.width)); };
    const auto sy = [&frame](int n) {
        return int(std::lround(double(frame.height - n) * frame.target.height() / frame.height));
    };
    const int left = std::min(sx(x), frame.target.width() - 1);
    const int bottom = std::min(sy(y + h), frame.target.height() - 1);
    source = {left, bottom, std::max(left + 1, sx(x + w)), std::max(bottom + 1, sy(y))};
    if (source.right - source.left > output.right - output.left || source.top - source.bottom > output.top - output.bottom) {
        // A single bilinear blit skips texels when downsampling beyond 2:1.
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (!sprites_.copy_color(frame.target.colorTexture(), frame.target.width(), frame.target.height(),
                                 source, output, GlesSprites::ColorFilter::Area))
            return false;
    } else {
        glDisable(GL_SCISSOR_TEST);
        frame.target.blit(0, source, output, GL_LINEAR);
    }
    return glGetError() == GL_NO_ERROR;
}
