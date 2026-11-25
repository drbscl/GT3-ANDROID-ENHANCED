#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace host_toc {

struct Node {
    std::string name;
    bool dir = false;
    uint32_t size = 0;
    std::vector<Node> children;
    uint32_t offset = 0;
};

inline void sort(Node &node)
{
    std::sort(node.children.begin(), node.children.end(),
              [](const Node &a, const Node &b) { return a.name < b.name; });
    for (Node &child : node.children)
        sort(child);
}

namespace detail {

constexpr uint32_t kRoot = 0x14;
constexpr uint32_t kMaxSize = 0xFFFFFF;  // names are 24-bit offsets

inline bool measure(Node &node, uint32_t &records, uint32_t &names)
{
    if (node.children.size() > kMaxSize / 4 || node.name.size() >= kMaxSize - names)
        return false;
    const uint32_t bytes = node.dir && !node.children.empty()
            ? 0xC + 4 * static_cast<uint32_t>(node.children.size()) : 0x10;
    if (bytes > kMaxSize - records)
        return false;
    node.offset = records;
    records += bytes;
    names += static_cast<uint32_t>(node.name.size()) + 1;
    for (Node &child : node.children)
        if (!measure(child, records, names))
            return false;
    return true;
}

inline void put(uint8_t *image, uint32_t offset, uint32_t value)
{
    for (unsigned byte = 0; byte < 4; ++byte)
        image[offset + byte] = static_cast<uint8_t>(value >> (8 * byte));
}

inline void write(const Node &node, uint32_t parent, uint8_t *image, uint32_t &nameOffset)
{
    const uint32_t off = node.offset;
    put(image, off, nameOffset | (node.dir ? (1u << 24) : 0));
    std::memcpy(image + nameOffset, node.name.c_str(), node.name.size() + 1);
    nameOffset += static_cast<uint32_t>(node.name.size()) + 1;
    if (!node.dir) {
        put(image, off + 4, 0); // File resolution uses host paths, not sectors.
        put(image, off + 8, node.size);
        put(image, off + 0xC, 0);
        return;
    }
    put(image, off + 4, static_cast<uint32_t>(node.children.size()) + 1);
    put(image, off + 8, parent);
    if (node.children.empty())
        put(image, off + 0xC, 0);
    for (size_t i = 0; i < node.children.size(); ++i)
        put(image, off + 0xC + 4 * static_cast<uint32_t>(i), node.children[i].offset);
    for (const Node &child : node.children)
        write(child, off, image, nameOffset);
}

} // namespace detail

inline uint8_t *build(Node &root, void *(*alloc)(uint32_t), uint32_t *size)
{
    *size = 0;
    uint32_t records = detail::kRoot, names = 0;
    if (!detail::measure(root, records, names) || names > detail::kMaxSize - records)
        return nullptr;
    auto *image = static_cast<uint8_t *>(alloc(records + names));
    if (!image)
        return nullptr;
    std::memcpy(image, "RoFS", 4);
    detail::put(image, 4, 0x20002);
    detail::put(image, 8, records + names);
    detail::put(image, 12, records);
    detail::put(image, 16, names);
    uint32_t nameOffset = records;
    detail::write(root, 0, image, nameOffset);
    *size = records + names;
    return image;
}

} // namespace host_toc
