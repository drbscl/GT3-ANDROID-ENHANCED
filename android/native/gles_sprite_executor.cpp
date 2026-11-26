#include "gles_sprite_executor.h"

#include "platform/log.h"

#include <algorithm>
#include <cmath>

namespace {
namespace gs = pgl::gs;
namespace prim = pgl::prim;

constexpr GLenum kCompare[] = {GL_NEVER, GL_ALWAYS, GL_LESS, GL_LEQUAL, GL_EQUAL,
                              GL_GEQUAL, GL_GREATER, GL_NOTEQUAL};
constexpr GLenum kFixedFactor[] = {GL_ZERO, GL_ONE, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA,
                                   GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR};
constexpr GLenum kBlendOp[] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT};
static_assert(sizeof(kCompare) / sizeof(*kCompare) == static_cast<unsigned>(gs::Compare::NotEqual) + 1);
constexpr uint64_t kTextureKey = ~((7ull << 34) | (7ull << 61)); // Ignore TFX/TCC and CLD.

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
}

bool GlesSpriteExecutor::submit(const pglr::CmdList &list, const Sublists *sublists)
{
    designX_ = designY_ = 1.0f;
    halfBlock_.reset();
    return sprites_.init() && execute(list, sublists, 0) && glGetError() == GL_NO_ERROR;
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
            pclog::write("GLES: unsupported or invalid GS command %u at index %zu", unsigned(type), i);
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
    case pglr::CMD_TEX_SOURCE: return texture_source(*static_cast<const TexSource *>(payload));
    case pglr::CMD_PRIM: return draw(*static_cast<const pglr::CmdPrim *>(payload));
    case pglr::CMD_STRIP: return draw_strip(*static_cast<const pglr::CmdStrip *>(payload));
    case pglr::CMD_TRI16: return draw_tri16(*static_cast<const pglr::CmdTri16 *>(payload));
    case pglr::CMD_GIF: return gif(*static_cast<const pglr::CmdGif *>(payload));
    case pglr::CMD_READBACK: return readback(*static_cast<const pglr::CmdReadback *>(payload));
    case pglr::CMD_HALF_BLEND: return half_blend(*static_cast<const pglr::CmdHalfBlend *>(payload));
    case pglr::CMD_DESIGN: {
        const auto &design = *static_cast<const pglr::CmdDesign *>(payload);
        designX_ = design.kx;
        designY_ = design.ky;
        return true;
    }
    default: return false;
    }
}

bool GlesSpriteExecutor::define_target(const pglr::CmdTarget &cmd)
{
    if (cmd.w < 0) {
        if (halfBlock_ == cmd.base)
            halfBlock_.reset();
        targets_.erase(cmd.base);
        return true;
    }
    if (!cmd.w || cmd.h <= 0)
        return false;
    const bool detail = cmd.dx > 0.0f;
    if (!detail && cmd.psm > gs::PSMCT24)
        return false;

    auto &frame = targets_[cmd.base];
    if (frame.width != cmd.w || frame.height != cmd.h) {
        frame.dx = frame.dy = 1.0f;
        frame.declared = false;
        frame.needsClear = true;
    }
    frame.width = cmd.w;
    frame.height = cmd.h;
    if (detail) {
        const float dx = std::clamp(cmd.dx, 1.0f, 16.0f);
        const float dy = std::clamp(cmd.dy, 1.0f, 16.0f);
        frame.needsClear |= frame.dx != dx || frame.dy != dy;
        frame.dx = dx;
        frame.dy = dy;
    } else {
        frame.needsClear |= frame.psm != cmd.psm;
        frame.psm = cmd.psm;
        frame.declared = true;
    }
    return true;
}

bool GlesSpriteExecutor::prepare(Frame &frame)
{
    if (!frame.needsClear)
        return true;
    const float width = frame.width * frame.dx;
    const float height = frame.height * frame.dy;
    if (!(width >= 1.0f && width <= 8192.0f && height >= 1.0f && height <= 8192.0f))
        return false;
    if (!frame.target.resize(static_cast<GLsizei>(std::round(width)), static_cast<GLsizei>(std::round(height))))
        return false;
    frame.target.bind();
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClearDepthf(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    frame.needsClear = false;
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
        if (!halfSnapshot_.resize(w, h))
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
    auto it = targets_.find(read.sbp);
    if (read.flags || !read.dst || read.spsm != gs::PSMCT32 || it == targets_.end())
        return false;
    auto &frame = it->second;
    if (!frame.declared || read.w <= 0 || read.h <= 0 || read.sx < 0 || read.sy < 0 ||
        read.sx > frame.width - read.w || read.sy > frame.height - read.h || !prepare(frame))
        return false;

    const auto &target = frame.target;
    const int dw = target.width(), dh = target.height();
    int x = read.sx, y = frame.height - read.sy - read.h;
    GLuint source = target.framebuffer();
    if (dw != frame.width || dh != frame.height) {
        if (!readbackTarget_.resize(read.w, read.h))
            return false;
        const auto scaleX = [&](int v) { return v * dw / frame.width; };
        const auto scaleY = [&](int v) { return v * dh / frame.height; };
        glDisable(GL_SCISSOR_TEST);
        source = readbackTarget_.framebuffer();
        target.blit(source, {scaleX(x), scaleY(y), scaleX(x + read.w), scaleY(y + read.h)},
                    {0, 0, read.w, read.h}, GL_NEAREST);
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

void GlesSpriteExecutor::set_register(unsigned context, unsigned index, uint64_t value)
{
    auto &r = contexts_[context];
    r.reg[index] = value;
    if (index == gs::REG_TEX2) {
        constexpr uint64_t mask = (0x3Full << 20) | (~0ull << 37);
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
    const auto info = gstex::TexClut::decode(r.gen[gs::GEN_TEXCLUT]);
    clut_.load(vram_, tex, &info);
    ++paletteGeneration_;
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
            contexts_[0].gen[i] = contexts_[1].gen[i] = value;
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
            contexts_[0].gen[i] = contexts_[1].gen[i] = regs.gen[i];
        mask &= mask - 1;
    }
}

bool GlesSpriteExecutor::upload(const pglr::CmdUpload &cmd)
{
    if (!vram_.blockCount())
        vram_.reset(0, gstex::GS_MEM_BLOCKS);
    if (!upload_image(vram_, cmd))
        return false;
    ++uploadGeneration_;
    return true;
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
    sourceVram_.reset(source.firstBlock, source.blocks);
    const auto *uploads = reinterpret_cast<const pglr::CmdUpload *>(&source + 1);
    for (uint32_t i = 0; i < source.transferCount; ++i)
        if (!upload_image(sourceVram_, uploads[i]))
            return false;
    return true;
}

GLuint GlesSpriteExecutor::texture(const gstex::Tex0 &format, uint64_t texa, uint64_t texclut)
{
    const uint64_t packed = format.encode() & kTextureKey;
    if (uses_source(packed)) {
        if (!sourceReady_ || sourceAlpha_ != texa || sourceClut_ != texclut) {
            if (!sourceVram_.written(format.tbp0))
                return 0;
            gstex::ClutBuffer palette;
            const auto info = gstex::TexClut::decode(texclut);
            if (gstex::psm_indexed(format.psm))
                palette.load(sourceVram_, format, &info);
            sourceReady_ = sourceTexture_.upload(sourceVram_, format, &palette, gstex::Texa::decode(texa), staging_);
            if (!sourceReady_)
                return 0;
            sourceAlpha_ = texa;
            sourceClut_ = texclut;
        }
        return sourceTexture_.id();
    }
    if (!vram_.written(format.tbp0) || targets_.count(format.tbp0))
        return 0;
    auto &tex = texture_;
    const auto palette = gstex::psm_indexed(format.psm) ? paletteGeneration_ : 0;
    if (tex.format != packed || tex.alpha != texa || tex.upload != uploadGeneration_ || tex.palette != palette) {
        if (!tex.res.upload(vram_, format, &clut_, gstex::Texa::decode(texa), staging_))
            return 0;
        tex.format = packed;
        tex.alpha = texa;
        tex.upload = uploadGeneration_;
        tex.palette = palette;
    }
    return tex.res.id();
}

bool GlesSpriteExecutor::draw(const pglr::CmdPrim &cmd)
{
    if (cmd.n == 0)
        return true;
    if (cmd.n < 0 || (cmd.n & 1) || (cmd.flags & ~uint32_t(PGLR_HALF_HEIGHT)))
        return false;
    const auto *vertices = reinterpret_cast<const prim::GsVertex *>(&cmd + 1);
    for (int i = 0; i < cmd.n; i += 2)
        if (vertices[i].kick || !vertices[i + 1].kick)
            return false;
    return draw(cmd.prim, vertices, cmd.n);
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

bool GlesSpriteExecutor::draw(uint32_t bits, const prim::GsVertex *vertices, int count,
                             const pglr::CmdStrip *strip, const pglr::CmdTri16 *tri16)
{
    const auto &r = contexts_[(bits & prim::PRIM_CTXT) != 0];
    const auto state = gs::translate(r, bits);
    constexpr uint16_t manualBlendFlags = gs::INEXACT_BLEND_FORM | gs::INEXACT_BLEND_FIX | gs::INEXACT_BLEND_AD;
    const bool projected = strip || tri16;
    const auto expected = strip ? gs::PrimType::TriStrip : tri16 ? gs::PrimType::Triangle : gs::PrimType::Sprite;
    if (state.prim.type != expected || state.date || state.fog || state.scanmask ||
        (state.inexact & ~manualBlendFlags))
        return false;
    const auto reg = gs::decodeFrame(r.reg[gs::REG_FRAME]);
    const auto frameBlock = reg.fbp * gstex::GS_PAGE_BLOCKS;
    auto it = targets_.find(frameBlock);
    if (it == targets_.end())
        return false;
    Frame &frame = it->second;
    if (!frame.declared || reg.psm != frame.psm)
        return false;
    if (state.depthTest) {
        const int z = gs::decodeZbuf(r.reg[gs::REG_ZBUF]).zbp;
        if (frame.zBuffer != -1 && frame.zBuffer != z)
            return false;
        if (frame.zBuffer == -1) {
            for (const auto &entry : targets_)
                if (entry.first != frameBlock && entry.second.zBuffer == z)
                    return false;
            frame.zBuffer = z;
        }
    }

    GlesSprites::Texture input{};
    const GlesSprites::Texture *sampling = nullptr;
    float texW = 1, texH = 1;
    if (state.prim.tme) {
        const auto format = gstex::Tex0::decode(r.reg[gs::REG_TEX0]);
        const auto filter = gstex::Tex1::decode(r.reg[gs::REG_TEX1]);
        if ((state.prim.fst == projected) || filter.mxl || filter.mmin > 1 || filter.mmin != filter.mmag)
            return false;
        const GLuint id = texture(format, r.gen[gs::GEN_TEXA], r.gen[gs::GEN_TEXCLUT]);
        if (!id)
            return false;
        input = {id, gstex::Clamp::decode(r.reg[gs::REG_CLAMP]), format.tfx, format.tcc != 0,
                 (bits & prim::PRIM_FULL_COLOR) != 0, filter.mmag != 0};
        sampling = &input;
        texW = format.width();
        texH = format.height();
    }
    if (!prepare(frame))
        return false;
    frame.target.bind();
    const bool manualBlend = !blend(state.blend);
    if (manualBlend)
        glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_SCISSOR_TEST);
    const auto bounds = state.scissor;
    const auto scaleX = [&frame](int x) { return std::clamp(x, 0, frame.width) * frame.target.width() / frame.width; };
    const auto scaleY = [&frame](int y) { return std::clamp(y, 0, frame.height) * frame.target.height() / frame.height; };
    const int left = scaleX(bounds.x0), right = scaleX(bounds.x1 + 1);
    const int top = scaleY(bounds.y0), bottom = scaleY(bounds.y1 + 1);
    glScissor(left, frame.target.height() - bottom, std::max(0, right - left), std::max(0, bottom - top));
    if (state.depthTest) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(kCompare[static_cast<unsigned>(state.depthFunc)]);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
    const GlesSprites::View view{state.offset.ofx, state.offset.ofy, float(frame.width), float(frame.height),
                                 frame.target.width(), frame.target.height(), state.zpsm, designX_, designY_};
    const auto passState = [&](const gs::Pass &pass) {
        glDepthMask(pass.depthWrite);
        glColorMask((pass.writeMask & gs::WRITE_R) != 0, (pass.writeMask & gs::WRITE_G) != 0,
                    (pass.writeMask & gs::WRITE_B) != 0, (pass.writeMask & gs::WRITE_A) != 0);
        return GlesSprites::Alpha{pass.gate, state.alphaFunc, state.aref, state.fba};
    };
    if (projected && state.passCount) {
        const auto &vu = strip ? strip->vu : tri16->vu;
        if (!vu.prog)
            return true;
        const uint32_t program = vu.prog >= 0x33e ? vu.prog - 0x33e : vu.prog - 0x320;
        if (program != 0 && program != 0xa && program != 0x14)
            return false;
        projected_.resize(count);
        const float sx = 2.0f * vu.viewScale[0] / view.gsWidth;
        const float sy = -2.0f * vu.viewScale[1] / view.gsHeight;
        const float cx = 2.0f * (vu.viewCenter[0] - view.offsetX * (1.0f / 16) + 0.5f * view.gsWidth / view.pixelWidth) /
                         view.gsWidth - 1.0f;
        const float cy = 1.0f - 2.0f * (vu.viewCenter[1] - view.offsetY * (1.0f / 16) +
                                       0.4375f * view.gsHeight / view.pixelHeight) / view.gsHeight;
        const float sz = 2.0f * prim::depthOf(1, view.zPsm);
        for (int i = 0; i < count; ++i) {
            const float x = strip ? strip->xyz[3 * i] : tri16->xyzw[4 * i];
            const float y = strip ? strip->xyz[3 * i + 1] : tri16->xyzw[4 * i + 1];
            const float z = strip ? strip->xyz[3 * i + 2] : tri16->xyzw[4 * i + 2];
            float clip[4];
            for (unsigned j = 0; j < 4; ++j)
                clip[j] = x * vu.m[j] + y * vu.m[j + 4] + z * vu.m[j + 8] + vu.m[j + 12];
            const float w = clip[3];
            auto &v = projected_[i];
            v.xyzw[0] = clip[0] * sx + w * cx;
            v.xyzw[1] = clip[1] * sy + w * cy;
            v.xyzw[2] = (clip[2] * vu.viewScale[2] + w * vu.viewCenter[2]) * sz - w;
            v.xyzw[3] = w;
            if (strip) {
                v.st[0] = strip->st ? strip->st[2 * i] * texW : 0;
                v.st[1] = strip->st ? strip->st[2 * i + 1] * texH : 0;
                v.rgba = strip->rgba ? strip->rgba[i] : strip->constRgba;
            } else {
                v.st[0] = tri16->st ? tri16->st[2 * i] * (texW * (1.0f / 4096.0f)) : 0;
                v.st[1] = tri16->st ? tri16->st[2 * i + 1] * (texH * (1.0f / 4096.0f)) : 0;
                v.rgba = tri16->rgba ? tri16->rgba[i] : 0x80808080;
            }
        }
        sprites_.load_triangles(projected_.data(), count);
        if (program) {
            glEnable(GL_CULL_FACE);
            const bool mirror = (vu.viewScale[0] < 0) != (vu.viewScale[1] > 0);
            glCullFace((program == 0xa) != mirror ? GL_BACK : GL_FRONT);
            glFrontFace(GL_CCW);
        }
        const auto equation = gs::decodeAlpha(r.reg[gs::REG_ALPHA]);
        const int height = frame.target.height();
        const int glBottom = height - bottom, glTop = height - top;
        const GLenum mode = strip ? GL_TRIANGLE_STRIP : GL_TRIANGLES;
        const auto render = [&](int first, int n, const GlesSprites::Blend *b) {
            for (unsigned p = 0; p < state.passCount; ++p)
                sprites_.draw_triangles(mode, first, n, state.prim.iip, sampling, passState(state.pass[p]), b);
        };
        const int groups = strip && strip->nStrips ? strip->nStrips : 1;
        for (int g = 0, first = 0; g < groups && first < count; ++g) {
            const int n = strip && strip->nStrips ? std::min<int>(strip->lengths[g], count - first) : count;
            if (!manualBlend && state.passCount == 1) {
                if (n >= 3)
                    render(first, n, nullptr);
            } else {
                for (int i = 0; i + 2 < n; i += strip ? 1 : 3) {
                    if (program && strip)
                        glFrontFace(i & 1 ? GL_CW : GL_CCW);
                    if (!manualBlend) {
                        render(first + i, 3, nullptr);
                        continue;
                    }
                    float x0 = right, x1 = left, y0 = glTop, y1 = glBottom;
                    for (int j = 0; j != 3; ++j) {
                        const auto &v = projected_[first + i + j];
                        if (!(v.xyzw[3] > 0) || !std::isfinite(v.xyzw[0]) || !std::isfinite(v.xyzw[1])) {
                            x0 = left; x1 = right; y0 = glBottom; y1 = glTop;
                            break;
                        }
                        const float x = (v.xyzw[0] / v.xyzw[3] + 1) * (0.5f * frame.target.width());
                        const float y = (v.xyzw[1] / v.xyzw[3] + 1) * (0.5f * height);
                        x0 = std::min(x0, x); x1 = std::max(x1, x);
                        y0 = std::min(y0, y); y1 = std::max(y1, y);
                    }
                    const int l = static_cast<int>(std::floor(std::max<float>(left, x0)));
                    const int r = static_cast<int>(std::ceil(std::min<float>(right, x1)));
                    const int b = static_cast<int>(std::floor(std::max<float>(glBottom, y0)));
                    const int t = static_cast<int>(std::ceil(std::min<float>(glTop, y1)));
                    if (r <= l || t <= b)
                        continue;
                    sprites_.capture(l, b, r - l, t - b);
                    const GlesSprites::Blend blend{equation, l, b, reg.psm == gs::PSMCT24};
                    render(first + i, 3, &blend);
                }
            }
            first += n;
        }
        return true;
    }
    if (projected)
        return true;
    const auto drawPass = [&](const gs::Pass &pass, const prim::GsVertex *pairs, GLsizei count,
                              const GlesSprites::Blend *blend = nullptr) {
        const auto alpha = passState(pass);
        sprites_.draw(pairs, count, view, sampling, &alpha, blend);
    };
    if (manualBlend && state.passCount) {
        const auto equation = gs::decodeAlpha(r.reg[gs::REG_ALPHA]);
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
            const GlesSprites::Blend blend{equation, x0, glBottom, reg.psm == gs::PSMCT24};
            for (unsigned p = 0; p < state.passCount; ++p)
                drawPass(state.pass[p], vertices + i, 1, &blend);
        }
    } else if (state.passCount == 1) {
        drawPass(state.pass[0], vertices, count / 2);
    } else if (state.passCount == 2) {
        // Preserve GS draw order when pass and fail sprites overlap.
        for (int i = 0; i < count; i += 2) {
            drawPass(state.pass[0], vertices + i, 1);
            drawPass(state.pass[1], vertices + i, 1);
        }
    }
    return true;
}

bool GlesSpriteExecutor::blit(uint32_t frameBlock, GLuint destination, GlesRenderTarget::Rect source,
                              GlesRenderTarget::Rect output, GLenum filter) const
{
    const auto it = targets_.find(frameBlock);
    if (it == targets_.end() || it->second.needsClear || destination == it->second.target.framebuffer())
        return false;
    glDisable(GL_SCISSOR_TEST);
    it->second.target.blit(destination, source, output, filter);
    return glGetError() == GL_NO_ERROR;
}

bool GlesSpriteExecutor::blit_display(uint32_t frameBlock, uint32_t psm, int x, int y, int w, int h,
                                     GlesRenderTarget::Rect output) const
{
    const auto it = targets_.find(frameBlock);
    if (it == targets_.end())
        return false;
    const Frame &frame = it->second;
    if (frame.needsClear || frame.psm != psm || x < 0 || y < 0 || w <= 0 || h <= 0 ||
        x > frame.width || y > frame.height || w > frame.width - x || h > frame.height - y)
        return false;
    const auto sx = [&frame](int n) { return n * frame.target.width() / frame.width; };
    const auto sy = [&frame](int n) { return (frame.height - n) * frame.target.height() / frame.height; };
    return blit(frameBlock, 0, {sx(x), sy(y + h), sx(x + w), sy(y)}, output, GL_LINEAR);
}
