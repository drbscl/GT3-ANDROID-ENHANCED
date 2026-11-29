#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "engine/pgl/native/gs_tex_decode.h"
#include "engine/pgl/native/gs_tex_layout.h"

// The cache remembers the exact GS pages and blocks a texture reads. Fully
// covered pages need one stamp, and an untouched/older page cannot make a
// cached texture stale. Partial pages still compare only the blocks it reads.
class GsTextureEpochs {
public:
    struct Page {
        uint32_t index, blocks;
    };
    using Coverage = std::vector<Page>;

    static Coverage capture(const gstex::Tex0 &format)
    {
        std::array<uint32_t, kPages> pages{};
        blocks(format.psm, format.tbp0, format.tbw, {0, 0, format.width(), format.height()},
               [&](uint32_t block) { pages[block / kPageBlocks] |= 1u << (block % kPageBlocks); });
        Coverage result;
        result.reserve(std::count_if(pages.begin(), pages.end(), [](uint32_t mask) { return mask != 0; }));
        for (uint32_t i = 0; i < kPages; ++i) {
            if (pages[i])
                result.push_back({i, pages[i]});
        }
        return result;
    }

    // vram is the complete 4 MiB GS space. The game can DMA the same
    // texture set every frame. Only a change in the actual bytes should
    // force the corresponding resident GPU textures to be decoded again.
    void mark(const gstex::TexSpace &vram, uint32_t format, uint32_t base, uint32_t width, const gstex::Rect &rect)
    {
        if (!lastBytes_)
            lastBytes_.reset(new uint8_t[gstex::GS_MEM_BLOCKS * gstex::GS_BLOCK_BYTES]);
        const auto stamp = generation_ + 1;
        blocks(format, base, width, rect, [&](uint32_t block) {
            if (block_[block] == stamp)
                return;
            const auto *bytes = vram.block(block);
            auto *previous = lastBytes_.get() + block * gstex::GS_BLOCK_BYTES;
            if (block_[block] && std::memcmp(bytes, previous, gstex::GS_BLOCK_BYTES) == 0)
                return;
            std::memcpy(previous, bytes, gstex::GS_BLOCK_BYTES);
            block_[block] = stamp;
            page_[block / kPageBlocks] = stamp;
            generation_ = stamp;
        });
    }

    uint64_t generation() const { return generation_; }

    static std::size_t bytes(const Coverage &coverage)
    {
        std::size_t blocks = 0;
        for (const auto &page : coverage)
            blocks += __builtin_popcount(page.blocks);
        return blocks * gstex::GS_BLOCK_BYTES;
    }

    static bool matches(const gstex::TexSpace &vram, const Coverage &coverage, const uint8_t *previous)
    {
        return each_span(vram, coverage, [&](const uint8_t *data, std::size_t size) {
            if (std::memcmp(data, previous, size) != 0)
                return false;
            previous += size;
            return true;
        });
    }

    static void save(const gstex::TexSpace &vram, const Coverage &coverage, uint8_t *destination)
    {
        each_span(vram, coverage, [&](const uint8_t *data, std::size_t size) {
            std::memcpy(destination, data, size);
            destination += size;
            return true;
        });
    }

    uint64_t newest(const Coverage &coverage, uint64_t previous) const
    {
        // The stamps only increase, and coverage doesn't change while cached.
        uint64_t stamp = previous;
        for (const auto &entry : coverage) {
            const auto pageStamp = page_[entry.index];
            if (pageStamp <= stamp)
                continue;
            if (entry.blocks == UINT32_MAX) {
                stamp = pageStamp;
                continue;
            }
            const auto *page = block_.data() + entry.index * kPageBlocks;
            for (uint32_t remaining = entry.blocks; remaining; remaining &= remaining - 1)
                stamp = std::max(stamp, page[__builtin_ctz(remaining)]);
        }
        return stamp;
    }

private:
    static constexpr uint32_t kPageBlocks = gstex::GS_PAGE_BLOCKS;
    static constexpr uint32_t kPages = gstex::GS_MEM_BLOCKS / kPageBlocks;
    static_assert(kPageBlocks == 32);

    template<class Fn>
    static bool each_span(const gstex::TexSpace &vram, const Coverage &coverage, Fn visit)
    {
        for (const auto &page : coverage) {
            const uint32_t first = page.index * kPageBlocks;
            if (page.blocks == UINT32_MAX) {
                if (!visit(vram.block(first), kPageBlocks * gstex::GS_BLOCK_BYTES))
                    return false;
                continue;
            }
            for (uint32_t remaining = page.blocks; remaining; remaining &= remaining - 1) {
                if (!visit(vram.block(first + __builtin_ctz(remaining)), gstex::GS_BLOCK_BYTES))
                    return false;
            }
        }
        return true;
    }

    template<class Fn>
    static void blocks(uint32_t psm, uint32_t base, uint32_t bw, const gstex::Rect &rect, Fn visit)
    {
        const auto g = gstex::psm_geom(psm);
        for (uint32_t y = rect.y / g.blockH * g.blockH; y < rect.y + rect.h; y += g.blockH)
            for (uint32_t x = rect.x / g.blockW * g.blockW; x < rect.x + rect.w; x += g.blockW)
                visit(gstex::block_number(psm, base, bw, x & 2047, y & 2047) & (gstex::GS_MEM_BLOCKS - 1));
    }

    std::array<uint64_t, gstex::GS_MEM_BLOCKS> block_{};
    std::array<uint64_t, kPages> page_{};
    std::unique_ptr<uint8_t[]> lastBytes_;
    uint64_t generation_ = 1;
};
