#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace android_textures {

// A mip chain in upload order. All decoded colors are straight RGBA (255 is opaque).
enum class ImageFormat : uint32_t { rgba, bc7 };
struct Image {
    uint32_t w = 0, h = 0, levels = 0;
    ImageFormat format = ImageFormat::rgba;
    std::unique_ptr<uint8_t[]> pixels;
    size_t bytes = 0;

    bool allocate(uint32_t width, uint32_t height, uint32_t count, ImageFormat type);
};

size_t level_bytes(uint32_t w, uint32_t h, ImageFormat format);
uint32_t mip_count(uint32_t w, uint32_t h);
void generate_mips(Image &image);
using BitmapDecoder = bool (*)(const std::string &, Image &);
void set_bitmap_decoder(BitmapDecoder decode);
bool load_image(const std::string &path, const std::string &cache, bool dds, bool bc7, Image &out);
bool write_dump(const std::string &path, const uint32_t *pixels, uint32_t w, uint32_t h);

} // namespace android_textures
