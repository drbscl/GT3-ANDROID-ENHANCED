#include "gles_sprite_executor.h"

#include "engine/pgl/native/pgl_gif.h"
#include "engine/pgl/native/pgl_math.h"
#include "platform/log.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr unsigned kPrim = 0x00, kRgbaq = 0x01, kSt = 0x02, kUv = 0x03, kXyzf2 = 0x04, kXyz2 = 0x05,
                   kFog = 0x0A, kXyzf3 = 0x0C, kXyz3 = 0x0D, kAd = 0x0E, kNop = 0x0F,
                   kBitbltbuf = 0x50, kTrxpos = 0x51, kTrxreg = 0x52, kTrxdir = 0x53;
}

bool GlesSpriteExecutor::gif(const pglr::CmdGif &cmd)
{
    const char *failure = "GIFtag";
    unsigned failedReg = 0;
    uint64_t failedValue = 0;
    const bool ok = !(cmd.flags & ~uint32_t(PGLR_HALF_HEIGHT)) && pglr::walk_gif(cmd.data, cmd.qwc,
        [&](unsigned reg, uint64_t value) {
            if (gif_write(reg, value))
                return true;
            failure = "register";
            failedReg = reg;
            failedValue = value;
            return false;
        },
        [&](unsigned reg, const uint8_t *word) {
            if (gif_packed(reg, word))
                return true;
            failure = "packed register";
            failedReg = reg;
            std::memcpy(&failedValue, word, sizeof(failedValue));
            return false;
        },
        [&](const uint8_t *data, size_t length) {
            if (transfer_image(data, length))
                return true;
            failure = "image transfer";
            failedValue = length;
            return false;
        });
    if (!ok) {
        static thread_local unsigned rejected;
        const unsigned n = ++rejected;
        if (n <= 2 || (n & (n - 1)) == 0) {
            uint64_t tag[2]{};
            if (cmd.data && cmd.qwc)
                std::memcpy(tag, cmd.data, sizeof(tag));
            pclog::write("GLES: GIF packet rejected: %s 0x%x value 0x%llx; PRIM 0x%x, qwc %u, flags 0x%x, "
                         "tag 0x%llx registers 0x%llx", failure, failedReg,
                         static_cast<unsigned long long>(failedValue), gifPrim_, cmd.qwc, cmd.flags,
                         static_cast<unsigned long long>(tag[0]), static_cast<unsigned long long>(tag[1]));
        }
        gifVertices_.clear();
        gifTexcoords_.clear();
        gifHalfPair_ = false;
        transferBytes_ = 0;
        transferData_.clear();
        return false;
    }
    return flush_gif();
}

bool GlesSpriteExecutor::flush_gif()
{
    if (gifVertices_.empty())
        return true;
    const auto *stq = gifTexcoords_.empty() ? nullptr : gifTexcoords_.data();
    const bool ok = draw(gifPrim_, gifVertices_.data(), static_cast<int>(gifVertices_.size()), nullptr, nullptr,
                         nullptr, stq);
    gifVertices_.clear();
    gifTexcoords_.clear();
    return ok;
}

bool GlesSpriteExecutor::gif_vertex(uint16_t x, uint16_t y, uint32_t z, bool kick)
{
    using namespace pgl::prim;
    const auto type = gifPrim_ & 7;
    if (type < PRIM_LINE || type > PRIM_SPRITE)
        return false;
    const bool stq = (gifPrim_ & (PRIM_TME | PRIM_FST)) == PRIM_TME;
    if (stq && (type == PRIM_SPRITE || !std::isfinite(gifStq_[0]) || !std::isfinite(gifStq_[1]) ||
                !std::isfinite(gifStq_[2]) || !(gifStq_[2] > 0) || !std::isfinite(1.0f / gifStq_[2])))
        return false;
    gifVertex_.x = x;
    gifVertex_.y = y;
    gifVertex_.z = z;
    gifVertex_.kick = kick;
    if (type != PRIM_SPRITE) {
        gifVertices_.push_back(gifVertex_);
        if (stq)
            gifTexcoords_.push_back(gifStq_);
        return true;
    }
    gifHalfPair_ = !gifHalfPair_;
    if (gifHalfPair_) {
        gifFirst_ = gifVertex_;
    } else if (kick) {
        gifVertices_.push_back(gifFirst_);
        gifVertices_.push_back(gifVertex_);
    }
    return true;
}

bool GlesSpriteExecutor::gif_write(unsigned reg, uint64_t value)
{
    switch (reg) {
    case kRgbaq:
        gifVertex_.rgba = static_cast<uint32_t>(value);
        gifStq_[2] = pgl::u2f(static_cast<uint32_t>(value >> 32));
        return true;
    case kSt:
        gifStq_[0] = pgl::u2f(static_cast<uint32_t>(value));
        gifStq_[1] = pgl::u2f(static_cast<uint32_t>(value >> 32));
        return true;
    case kUv:
        gifVertex_.u = value & 0x3FFF;
        gifVertex_.v = (value >> 16) & 0x3FFF;
        return true;
    case kFog: gifVertex_.f = value >> 56; return true;
    case kXyzf2:
    case kXyzf3:
        gifVertex_.f = value >> 56;
        return gif_vertex(value, value >> 16, (value >> 32) & 0xFFFFFF, reg == kXyzf2);
    case kXyz2:
    case kXyz3:
        return gif_vertex(value, value >> 16, value >> 32, reg == kXyz2);
    case 0x0B:
    case kNop: return true;
    default: break;
    }
    if (!flush_gif())
        return false;
    switch (reg) {
    case kPrim:
        gifPrim_ = value & 0x7FF;
        gifHalfPair_ = false;
        return true;
    case kBitbltbuf: bitbltbuf_ = value; return true;
    case kTrxpos: trxpos_ = value; return true;
    case kTrxreg: trxreg_ = value; return true;
    case kTrxdir:
        if ((value & 3) != 0 || transferBytes_)
            return false;
        transfer_ = {uint32_t((bitbltbuf_ >> 32) & 0x3FFF), uint32_t((bitbltbuf_ >> 48) & 0x3F),
                     uint32_t((bitbltbuf_ >> 56) & 0x3F), int32_t((trxpos_ >> 32) & 0x7FF),
                     int32_t((trxpos_ >> 48) & 0x7FF), int32_t(trxreg_ & 0xFFF), int32_t((trxreg_ >> 32) & 0xFFF),
                     nullptr};
        if (!gstex::psm_valid(transfer_.dpsm) || transfer_.w == 0 || transfer_.h == 0)
            return false;
        transferBytes_ = gstex::image_bytes(transfer_.dpsm, transfer_.w, transfer_.h);
        return transferBytes_ != 0;
    default: return write_ad(reg, value);
    }
}

bool GlesSpriteExecutor::gif_packed(unsigned reg, const uint8_t *word)
{
    uint32_t w[4];
    std::memcpy(w, word, sizeof(w));
    switch (reg) {
    case kRgbaq:
        gifVertex_.rgba = (w[0] & 255) | ((w[1] & 255) << 8) | ((w[2] & 255) << 16) | ((w[3] & 255) << 24);
        return true;
    case kSt:
        gifStq_ = {pgl::u2f(w[0]), pgl::u2f(w[1]), pgl::u2f(w[2])};
        return true;
    case kUv:
        gifVertex_.u = w[0] & 0x3FFF;
        gifVertex_.v = w[1] & 0x3FFF;
        return true;
    case kFog: gifVertex_.f = (w[3] >> 4) & 255; return true;
    case kXyzf2:
        gifVertex_.f = (w[3] >> 4) & 255;
        return gif_vertex(w[0], w[1], (w[2] >> 4) & 0xFFFFFF, !(w[3] & 0x8000));
    case kXyz2: return gif_vertex(w[0], w[1], w[2], !(w[3] & 0x8000));
    case kAd: return gif_write(w[2] & 255, w[0] | (uint64_t(w[1]) << 32));
    default: return gif_write(reg, w[0] | (uint64_t(w[1]) << 32));
    }
}

bool GlesSpriteExecutor::transfer_image(const uint8_t *bytes, size_t length)
{
    if (length == 0)
        return true;
    if (transferBytes_ == 0 || !flush_gif())
        return false;
    const size_t need = transferBytes_ - transferData_.size();
    if (length < need || !transferData_.empty()) {
        const auto used = std::min(length, need);
        transferData_.insert(transferData_.end(), bytes, bytes + used);
        if (used < need)
            return true;
        bytes = transferData_.data();
    }
    transfer_.data = bytes;
    const bool ok = upload(transfer_);
    transfer_.data = nullptr;
    transferBytes_ = 0;
    transferData_.clear();
    return ok;
}
