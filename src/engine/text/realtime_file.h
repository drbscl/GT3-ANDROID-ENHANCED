#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// text/realtime.dat (MLTX): all on-disc addresses are little-endian offsets.
// A view borrows the original bytes; looking up text needs no relocated copy.
class RealtimeFile {
public:
    bool open(const void *bytes, size_t size)
    {
        *this = {};
        const auto *data = static_cast<const uint8_t *>(bytes);
        if (!data || size < kHeader || memcmp(data, "MLTX", 4) != 0)
            return false;
        const uint32_t blocks = word(data + 8);
        const uint32_t count = word(data + 12);
        const uint32_t stride = word(data + 16);
        if (blocks < kHeader || blocks > size || count > (blocks - kHeader) / kEntry ||
            (count != 0 && (!stride || stride > size - blocks)))
            return false;

        size_t names = kHeader + size_t(count) * kEntry;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t *entry = data + kHeader + i * kEntry;
            const uint32_t name = word(entry);
            if (name < names || name >= blocks || !memchr(data + name, 0, blocks - name) || word(entry + 4) >= stride)
                return false;
        }
        data_ = data;
        blocks_ = blocks;
        count_ = count;
        stride_ = stride;
        numBlocks_ = stride ? (size - blocks) / stride : 0;
        return true;
    }

    bool loaded() const { return data_ != nullptr; }

    // Returns null for an unavailable language, missing key or broken text.
    const char *lookup(const char *key, size_t block) const
    {
        if (block >= numBlocks_)
            return nullptr;
        size_t first = 0, last = count_;
        while (first < last) {
            const size_t mid = first + (last - first) / 2;
            const uint8_t *entry = data_ + kHeader + mid * kEntry;
            const auto *name = reinterpret_cast<const char *>(data_ + word(entry));
            const int cmp = strcmp(key, name);
            if (cmp == 0) {
                const uint32_t offset = word(entry + 4);
                const auto *text = reinterpret_cast<const char *>(data_ + blocks_ + block * stride_ + offset);
                return memchr(text, 0, stride_ - offset) ? text : nullptr;
            }
            if (cmp < 0)
                last = mid;
            else
                first = mid + 1;
        }
        return nullptr;
    }

private:
    static constexpr size_t kHeader = 0x14;
    static constexpr size_t kEntry = 8;

    static uint32_t word(const uint8_t *p)
    {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    const uint8_t *data_ = nullptr;
    uint32_t blocks_ = 0;
    uint32_t count_ = 0;
    uint32_t stride_ = 0;
    size_t numBlocks_ = 0;
};
