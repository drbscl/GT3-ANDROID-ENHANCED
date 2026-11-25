#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pglr {

// The GS accepts several successive tags (including after EOP) in one DMA
// request. Callbacks return false to reject an unsupported packet operation.
// Payload reads are bounded by the command's qword count, not NLOOP alone.
template <class Write, class Packed, class Image>
bool walk_gif(const void *data, uint32_t qwords, Write &&write, Packed &&packed, Image &&image)
{
    if (!data)
        return qwords == 0;
    auto *p = static_cast<const uint8_t *>(data);
    while (qwords) {
        uint64_t tag, regs;
        std::memcpy(&tag, p, 8);
        std::memcpy(&regs, p + 8, 8);
        p += 16;
        --qwords;
        const unsigned loops = tag & 0x7FFF;
        const unsigned format = (tag >> 58) & 3;
        const unsigned nreg = tag >> 60 ? tag >> 60 : 16;
        const unsigned entries = loops * nreg;
        const unsigned length = format == 0 ? entries : format == 1 ? (entries + 1) / 2 : loops;
        if (length > qwords)
            return false;
        if (format == 0) {
            if ((tag & (1ull << 46)) != 0 && !write(0, (tag >> 47) & 0x7FF))
                return false;
            for (unsigned l = 0; l < loops; ++l)
                for (unsigned r = 0; r < nreg; ++r, p += 16)
                    if (!packed((regs >> (4 * r)) & 15, p))
                        return false;
        } else if (format == 1) {
            const uint8_t *word = p;
            for (unsigned l = 0; l < loops; ++l) {
                for (unsigned r = 0; r < nreg; ++r, word += 8) {
                    const unsigned address = (regs >> (4 * r)) & 15;
                    if (address >= 0xE)
                        continue;
                    uint64_t value;
                    std::memcpy(&value, word, 8);
                    if (!write(address, value))
                        return false;
                }
            }
            p += 16 * length;
        } else {
            if (!image(p, size_t(length) * 16))
                return false;
            p += 16 * length;
        }
        qwords -= length;
    }
    return true;
}

} // namespace pglr
