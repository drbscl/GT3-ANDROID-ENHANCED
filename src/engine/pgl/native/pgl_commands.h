#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include "engine/pgl/native/pgl_bridge.h"

namespace pglr {

/* PC (CPU time, 2026-11-03): a * b (mod 2^64) inline.  The game is 32-bit:
 * a 64-bit product was a call of the runtime's _allmul, ~6% of the
 * executor's time in the keys' hashes (comb, hash_bytes, translate_memo). */
inline uint64_t mul64(uint64_t a, uint64_t b)
{
#if defined(_M_IX86)
    const uint32_t al = (uint32_t)a, ah = (uint32_t)(a >> 32), bl = (uint32_t)b, bh = (uint32_t)(b >> 32);
    return __emulu(al, bl) + ((uint64_t)(al * bh + ah * bl) << 32);
#else
    return a * b;
#endif
}

/* ======================================================================== */
/* Commands                                                                 */
/* ======================================================================== */

enum CmdType : uint8_t {
    CMD_REGS,           /* pgl's register flush */
    CMD_AD,             /* one A+D write */
    CMD_TARGET,         /* a render target's size */
    CMD_PRIM,           /* GS vertices */
    CMD_GIF,            /* a GIF block in the packet buffer */
    CMD_STRIP,          /* VU1 primitive program */
    CMD_TRI16,          /* tri_draw16 */
    CMD_MODEL,          /* a VU1 model part */
    CMD_UPLOAD,         /* an image upload */
    CMD_TEX1_UPLOAD,    /* a Tex1 set upload */
    CMD_READBACK,       /* a download */
    CMD_SUBCALL,        /* a recorded sub-list */
    CMD_PFX_COLOR,      /* the colour correction recipe */
    CMD_PFX_SPLIT,      /* the plane split recipe */
    CMD_FLARE_QUERY,    /* a lens-flare occlusion query (PglrFlareQuery) */
    CMD_HALF_BLEND,     /* the begin / end of draws at half strength (pglr_half_blend) */
    CMD_DESIGN,         /* the 2D design squeeze of the draws that follow (pglr_set_design_scale) */
    CMD_LINE_WIDTH,     /* the width of the lines that follow (pglr_set_line_width) */
    CMD_POST_AA,        /* a race view's 3D picture done: FXAA over it when chosen (pglr_post_aa) */
    CMD_GPU_SECTION,    /* GPU timing: the draws after it are this section's (pglr_gpu_section) */
    CMD_TEX_SOURCE      /* PC: the texture selected is a VRAM-less Tex1 set's (pglr_texture_source) */
};

/* PC (2026-11-05): key - the command's structure hashed as it is recorded
 * (cmd_regs_key / cmd_model_key, on the game thread, which has the time):
 * the resolved runs (pgl_exec.cpp run_scan_key) mix the keys of a run's
 * commands instead of reading their fields again. */
struct CmdRegs   { uint64_t mask; uint64_t reg[13]; uint64_t gen[10]; uint64_t key; };
struct CmdAd     { uint32_t addr; uint32_t pad; uint64_t value; };
/* (PC 2026-11-14: dx, dy above 0 - a buffer's detail, pglr_target_detail;
 * 0 for a size, w -1 for a buffer freed) */
struct CmdTarget { uint32_t base, fbw, psm; int32_t w, h; float dx, dy; };
struct CmdPrim   { uint32_t prim, flags; int32_t n; /* GsVertex[n] follow */ };
struct CmdGif    { const void *data; uint32_t qwc, flags; };
struct CmdStrip  {
    PglrVu1 vu; uint32_t prim; const float *xyz; const float *st; const uint32_t *rgba;
    uint32_t constRgba; int32_t n; int32_t nStrips; uint32_t flags; uint8_t lengths[64];
};
struct CmdTri16  { PglrVu1 vu; uint32_t prim; const int16_t *xyzw; const int16_t *st; const uint32_t *rgba; int32_t nTris; uint32_t flags; };
struct CmdModel  { PglrVu1 vu; PglrModelPart part; uint32_t flags; uint32_t pad; uint64_t key; };
struct CmdUpload { uint32_t dbp, dbw, dpsm; int32_t dx, dy, w, h; const void *data; };
/* vramBase: the block the set was linked for when the upload was recorded
 * (tex1_upload_packet baked its BITBLTBUF headers into the packet then; only
 * the pixels are DMA references, read when the list runs).  PC: followed by
 * copyBytes bytes, the set's header and tables then (registry_tex1_copy):
 * the game relinks them in place while the executor runs the list. */
struct CmdTex1   { const void *img; uint32_t vramBase; uint32_t copyBytes; };
/* flags: READBACK_FLARE, the flare result strip's (pglr_readback_flare) */
struct CmdReadback {
    uint32_t sbp, sbw, spsm; int32_t sx, sy, w, h; void *dst;
    PglrReadbackFunc cb; uintptr_t madr; uint32_t arg;
    uint32_t flags;
};
enum : uint32_t { READBACK_FLARE = 1u };
struct CmdSubcall { const void *key; };
struct CmdPfxColor { uint32_t src, dst, fbw; int32_t w, h; uint32_t colR, colG, colB; uint8_t curve[768]; };
struct CmdPfxSplit { uint32_t src, r, g, b; int32_t w, h; };
struct CmdHalfBlend { int32_t begin; uint32_t base, fbw, psm; int32_t w, h; };
struct CmdDesign { float kx, ky; };
struct CmdLineWidth { float px; };
struct CmdPostAa { uint32_t base; int32_t w, h; };
struct CmdSection { int32_t id; };
struct CmdTexSource { const void *img; uint32_t vramBase; uint64_t tex0; uint32_t copyBytes; };  /* (+ as CmdTex1) */

/* PC (2026-11-05): the structure keys of the commands (CmdRegs::key,
 * CmdModel::key) - a hash of the fields a resolved run depends on, the
 * variable ones left out: in a register flush the registers written and
 * their values but a TEX0 / TEX2's TBP0 and CBP (a set's VRAM place: the
 * binds read the registers themselves); in a model part the model, the
 * part, the lighting program, the PRIM override and the VU1 program (its
 * matrices, lighting block and morph weight are read at each replay). */
constexpr uint64_t kCmdTexAddrMask = ~(0x3FFFull | (0x3FFFull << 37));
inline uint64_t cmd_mix(uint64_t h, uint64_t v)
{
    h = mul64(h ^ v, 0xFF51AFD7ED558CCDull);
    return h ^ (h >> 29);
}
/* PC (2026-11-06): an A+D write's key for the resolved runs, worked out as it
 * is recorded (pglr_ad; pgl_exec.cpp): 0 for a write a run may not hold (a
 * vertex, a transfer: the run ends before it), else never 0 - the address and
 * the value, a TEX0 / TEX2's TBP0 and CBP left out. */
uint64_t cmd_ad_key(uint32_t addr, uint64_t value);

// value is nonzero; called in the register mask's hot path.
inline unsigned command_bit_index(uint32_t value)
{
#if defined(_MSC_VER)
    unsigned long index;
    _BitScanForward(&index, value);
    return static_cast<unsigned>(index);
#else
    return static_cast<unsigned>(__builtin_ctz(value));
#endif
}

inline uint64_t cmd_regs_key(uint64_t mask, const uint64_t *reg, const uint64_t *gen)
{
    /* (the shadows' order: pgl_state_gs.h REG_* - TEX2 8, TEX0 10) */
    uint64_t h = cmd_mix(0x3C6EF372FE94F82Bull, mask);
    uint32_t lo = (uint32_t)mask, hi = (uint32_t)(mask >> 32);
    while (lo != 0) {
        const unsigned b = command_bit_index(lo);
        lo &= lo - 1;
        const unsigned r = b & 15;
        if (r < 13) {
            uint64_t v = reg[r];
            if (r == 8 || r == 10)
                v &= kCmdTexAddrMask;
            h = cmd_mix(h, v);
        }
    }
    while (hi != 0) {
        const unsigned b = command_bit_index(hi);
        hi &= hi - 1;
        if (b < 10)
            h = cmd_mix(h, gen[b]);
    }
    return h;
}
inline uint64_t cmd_model_key(const PglrVu1 &vu, const PglrModelPart &part, uint32_t flags)
{
    uint64_t h = cmd_mix(0xA54FF53A5F1D36F1ull, (uint64_t)(uintptr_t)part.model);
    h = cmd_mix(h, (uint64_t)(uint32_t)part.part | (uint64_t)part.lightProg << 32);
    h = cmd_mix(h, (uint64_t)part.primMask | (uint64_t)part.primAttr << 32);
    if (part.hideOn != 0.0f) {
        /* PC (2026-11-07): the hide box (a run with it is another run) */
        uint32_t w[6];
        memcpy(w, part.hideC, 12);
        memcpy(w + 3, part.hideH, 12);
        h = cmd_mix(h, (uint64_t)w[0] | (uint64_t)w[1] << 32);
        h = cmd_mix(h, (uint64_t)w[2] | (uint64_t)w[3] << 32);
        h = cmd_mix(h, (uint64_t)w[4] | (uint64_t)w[5] << 32);
        h = cmd_mix(h, (uint64_t)(part.hideOn == 2.0f ? 2 : 1));   /* (the part whole, or the box) */
    }
    return cmd_mix(h, (uint64_t)flags | (uint64_t)vu.prog << 32);
}

/* A command list: commands in an arena, in program order. */
class CmdList {
public:
    void clear() { data_.clear(); offs_.clear(); keys_.clear(); }
    bool empty() const { return offs_.empty(); }
    size_t size() const { return offs_.size(); }
    /* Appends a command of type t with `bytes' of payload; returns it. */
    void *add(CmdType t, size_t bytes)
    {
        const size_t at = data_.size();
        const size_t total = 16 + ((bytes + 15) & ~size_t(15));
        data_.resize(at + total);
        data_[at] = static_cast<uint8_t>(t);
        offs_.push_back(static_cast<uint32_t>(at));
        keys_.push_back(0);
        return &data_[at + 16];
    }
    CmdType type(size_t i) const { return (CmdType)data_[offs_[i]]; }
    const void *payload(size_t i) const { return &data_[offs_[i] + 16]; }
    /* PC (2026-11-05): a command's structure key (CmdRegs::key, CmdModel::key)
     * beside the types, so the resolved runs' scan (pgl_exec.cpp
     * run_scan_key) reads a packed array instead of each command's payload
     * (a cache line each: 6 % of the executor) */
    uint64_t key(size_t i) const { return keys_[i]; }
    void set_last_key(uint64_t k) { keys_.back() = k; }

private:
    std::vector<uint8_t> data_;
    std::vector<uint32_t> offs_;
    std::vector<uint64_t> keys_;
};

}  // namespace pglr
