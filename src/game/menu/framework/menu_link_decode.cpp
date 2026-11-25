/* Convert the .mbl file's 32-bit offsets to a native menu graph. The
 * fixed prefix of each record remains byte-for-byte the same. */
#include "game/menu/framework/menu_links_internal.h"

#include <initializer_list>
#include <new>
#include <stdint.h>
#include <string.h>
#include <type_traits>

namespace gt2k_menu {
namespace {

constexpr size_t kPagePrefix = 0x108;
constexpr size_t kButtonPrefix = 0x148;
static_assert(std::is_standard_layout_v<LinkPage> && offsetof(LinkPage, items) >= kPagePrefix);
static_assert(std::is_standard_layout_v<ButtonData> && offsetof(ButtonData, subItems) >= kButtonPrefix);
static_assert(offsetof(LinkPage, count) == kPagePrefix - 4);
static_assert(offsetof(ButtonData, subCount) == kButtonPrefix - 4);

class Decode {
public:
    Decode(const void *file, size_t size, void *storage = nullptr)
        : bytes_(static_cast<const uint8_t *>(file)), size_(size), storage_(static_cast<uint8_t *>(storage)) {}

    bool archive(LinkFile **out)
    {
        if (size_ < 8)
            return false;
        LinkFile *file;
        if (!allocate(1, &file))
            return false;
        const uint32_t count = word(0);
        LinkPage **pages;
        if (!list(count, word(4), &pages, [&](uint32_t off, LinkPage **page) { return read_page(off, page); }))
            return false;
        if (file)
            *file = {static_cast<int>(count), pages};
        *out = file;
        return true;
    }

    size_t used() const { return used_; }

private:
    bool fits(size_t offset, size_t length) const
    {
        return offset <= size_ && length <= size_ - offset;
    }

    uint32_t word(size_t offset) const
    {
        const uint8_t *p = bytes_ + offset;
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    template <class T>
    bool allocate(size_t count, T **out)
    {
        // A valid file expands by less than 2x unless it reuses offsets.
        // Bound expansion too, so a corrupt branching graph cannot blow up.
        const size_t limit = size_ * 4;
        const size_t aligned = (used_ + alignof(T) - 1) & ~(alignof(T) - 1);
        if (aligned > limit || count > (limit - aligned) / sizeof(T))
            return false;
        *out = storage_ && count ? reinterpret_cast<T *>(storage_ + aligned) : nullptr;
        if (*out)
            *out = ::new (static_cast<void *>(*out)) T[count];
        used_ = aligned + count * sizeof(T);
        return true;
    }

    template <class T, class Read>
    bool list(uint32_t count, uint32_t offset, T ***out, Read read)
    {
        if (count == 0) {
            *out = nullptr;
            return true;
        }
        if (count > INT32_MAX || offset < 8 || offset > size_ || count > (size_ - offset) / 4 ||
            !allocate(count, out))
            return false;
        for (size_t i = 0; i < count; ++i) {
            T *entry;
            if (!read(word(offset + i * 4), &entry))
                return false;
            if (*out)
                (*out)[i] = entry;
        }
        return true;
    }

    bool read_page(uint32_t off, LinkPage **page)
    {
        if (off < 8 || !fits(off, kPagePrefix + 4) || !allocate(1, page) ||
            !strings(off, {0, 0x44, 0x84, 0xc4}))
            return false;
        ButtonData **items;
        if (!buttons(off + kPagePrefix - 4, 0, &items))
            return false;
        if (*page) {
            memcpy(*page, bytes_ + off, kPagePrefix);
            (*page)->items = items;
        }
        return true;
    }

    bool read_button(uint32_t off, int depth, ButtonData **button)
    {
        if (depth == 32 || off < 8 || !fits(off, kButtonPrefix + 4) || !allocate(1, button) ||
            !strings(off, {0, 0x40, 0x80, 0xc0, 0x100}))
            return false;
        ButtonData **items;
        if (!buttons(off + kButtonPrefix - 4, depth + 1, &items))
            return false;
        if (*button) {
            memcpy(*button, bytes_ + off, kButtonPrefix);
            (*button)->subItems = items;
        }
        return true;
    }

    bool buttons(size_t countField, int depth, ButtonData ***out)
    {
        return list(word(countField), word(countField + 4), out,
                    [&](uint32_t off, ButtonData **button) { return read_button(off, depth, button); });
    }

    bool strings(size_t base, std::initializer_list<size_t> offsets) const
    {
        for (size_t offset : offsets)
            if (!memchr(bytes_ + base + offset, 0, 0x40))
                return false;
        return true;
    }

    const uint8_t *bytes_;
    size_t size_;
    uint8_t *storage_;
    size_t used_ = 0;
};

} // namespace

LinkFile *decode_link_file(const void *file, size_t size, void *(*alloc)(size_t))
{
    if (!file || size > SIZE_MAX / 8)
        return nullptr;
    LinkFile *result;
    Decode measure(file, size);
    if (!measure.archive(&result))
        return nullptr;
    void *storage = alloc(measure.used());
    if (!storage)
        return nullptr;
    // The same traversal over immutable input was validated by the sizing pass.
    Decode build(file, size, storage);
    build.archive(&result);
    return result;
}

} // namespace gt2k_menu
