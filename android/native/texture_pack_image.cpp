#include "texture_pack_image.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <new>
#include <zlib.h>

#include "engine/pgl/native/gs_tex_decode.h"

namespace android_textures {
namespace {

using File = std::unique_ptr<FILE, decltype(&std::fclose)>;
BitmapDecoder decode_bitmap;
constexpr uint32_t kImageCache = 0x31505854; // TXP1, little endian
constexpr uint32_t kMaxSide = 8192;
constexpr uint32_t kMaxPixels = 16u << 20;

uint32_t little32(const uint8_t *p)
{
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

bool read(FILE *file, void *data, size_t bytes)
{
    return std::fread(data, 1, bytes, file) == bytes;
}

bool write(FILE *file, const void *data, size_t bytes)
{
    return std::fwrite(data, 1, bytes, file) == bytes;
}

bool finish(FILE *file, const std::string &temp, const std::string &path, bool success)
{
    success = std::fclose(file) == 0 && success;
    if (success && std::rename(temp.c_str(), path.c_str()) == 0)
        return true;
    std::remove(temp.c_str());
    return false;
}

bool cached(const std::string &path, Image &out)
{
    File file(std::fopen(path.c_str(), "rb"), std::fclose);
    uint32_t header[5];
    return file && read(file.get(), header, sizeof(header)) && header[0] == kImageCache &&
        header[4] == static_cast<uint32_t>(ImageFormat::rgba) &&
        out.allocate(header[1], header[2], header[3], ImageFormat::rgba) &&
        read(file.get(), out.pixels.get(), out.bytes);
}

void cache_image(const std::string &path, const Image &image)
{
    const std::string temp = path + ".tmp";
    FILE *f = std::fopen(temp.c_str(), "wb");
    if (!f)
        return;
    const uint32_t header[] = {kImageCache, image.w, image.h, image.levels, static_cast<uint32_t>(image.format)};
    finish(f, temp, path, write(f, header, sizeof(header)) && write(f, image.pixels.get(), image.bytes));
}

enum class Dds { rgba, rgbx, bgra, bgrx, bgr, bc1, bc2, bc3, bc7 };

struct Rgba { uint8_t r, g, b, a; };
static_assert(sizeof(Rgba) == 4);

Rgba rgb565(uint16_t word)
{
    const unsigned r = word >> 11, g = (word >> 5) & 63, b = word & 31;
    return {uint8_t(r << 3 | r >> 2), uint8_t(g << 2 | g >> 4), uint8_t(b << 3 | b >> 2), 255};
}

Rgba blend(Rgba a, Rgba b, int wa, int wb)
{
    int sum = wa + wb;
    return {uint8_t((a.r * wa + b.r * wb) / sum), uint8_t((a.g * wa + b.g * wb) / sum),
            uint8_t((a.b * wa + b.b * wb) / sum), 255};
}

void decompress_block(Dds type, const uint8_t *input, unsigned w, unsigned h, uint8_t *out, size_t stride)
{
    const uint8_t *color = input + (type == Dds::bc1 ? 0 : 8);
    const uint16_t c0 = color[0] | uint16_t(color[1]) << 8, c1 = color[2] | uint16_t(color[3]) << 8;
    const bool four = type != Dds::bc1 || c0 > c1;
    Rgba colors[4] = {rgb565(c0), rgb565(c1), {}, {}};
    colors[2] = four ? blend(colors[0], colors[1], 2, 1) : blend(colors[0], colors[1], 1, 1);
    colors[3] = four ? blend(colors[0], colors[1], 1, 2) : Rgba{};
    uint8_t alphas[8];
    uint64_t alpha = 0;
    if (type == Dds::bc2) {
        alpha = uint64_t(little32(input + 4)) << 32 | little32(input);
    } else if (type == Dds::bc3) {
        alphas[0] = input[0];
        alphas[1] = input[1];
        alpha = uint64_t(little32(input + 4)) << 16 | uint32_t(input[3]) << 8 | input[2];
        const int n = alphas[0] > alphas[1] ? 7 : 5;
        for (int i = 1; i < n; ++i)
            alphas[i + 1] = uint8_t(((n - i) * alphas[0] + i * alphas[1]) / n);
        if (n == 5) {
            alphas[6] = 0;
            alphas[7] = 255;
        }
    }
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            Rgba p = colors[(color[4 + y] >> (x * 2)) & 3];
            const unsigned i = y * 4 + x;
            if (type == Dds::bc2) p.a = ((alpha >> (i * 4)) & 15) * 17;
            if (type == Dds::bc3) p.a = alphas[(alpha >> (i * 3)) & 7];
            std::memcpy(out + y * stride + x * 4, &p, sizeof(p));
        }
    }
}

bool decode_dds(const std::string &path, bool bc7, Image &out)
{
    File f(std::fopen(path.c_str(), "rb"), std::fclose);
    auto *file = f.get();
    uint8_t hd[128];
    if (!f || !read(file, hd, sizeof(hd)) || little32(hd) != 0x20534444u || little32(hd + 4) != 124 ||
        little32(hd + 76) != 32 || (little32(hd + 112) & (0x200u | 0x200000u)))
        return false;
    const uint32_t h = little32(hd + 12), w = little32(hd + 16);
    if (!w || !h || w > kMaxSide || h > kMaxSide || w * h > kMaxPixels)
        return false;
    const uint32_t mips = std::clamp(little32(hd + 28), 1u, mip_count(w, h));
    const uint32_t flags = little32(hd + 80);
    Dds type;
    if (flags & 4) {
        switch (little32(hd + 84)) {
        case 0x31545844: type = Dds::bc1; break; // DXT1
        case 0x32545844: case 0x33545844: type = Dds::bc2; break;
        case 0x34545844: case 0x35545844: type = Dds::bc3; break;
        case 0x30315844: {
            uint8_t dx[20];
            if (!read(file, dx, sizeof(dx)) || little32(dx + 4) != 3 || (little32(dx + 8) & 4) || little32(dx + 12) != 1)
                return false;
            switch (little32(dx)) {
            case 71: case 72: type = Dds::bc1; break;
            case 74: case 75: type = Dds::bc2; break;
            case 77: case 78: type = Dds::bc3; break;
            case 98: case 99: type = Dds::bc7; break;
            case 28: case 29: type = Dds::rgba; break;
            case 87: case 91: type = Dds::bgra; break;
            case 88: case 93: type = Dds::bgrx; break;
            default: return false;
            }
            break;
        }
        default: return false;
        }
    } else if (flags & 0x40) {
        const uint32_t bits = little32(hd + 88), red = little32(hd + 92), green = little32(hd + 96),
            blue = little32(hd + 100), alpha = little32(hd + 104);
        if (green != 0xff00u)
            return false;
        const bool useAlpha = (flags & 1) && alpha == 0xff000000u;
        if (red == 0xff0000u && blue == 0xffu && (bits == 24 || bits == 32))
            type = bits == 24 ? Dds::bgr : useAlpha ? Dds::bgra : Dds::bgrx;
        else if (red == 0xffu && blue == 0xff0000u && bits == 32)
            type = useAlpha ? Dds::rgba : Dds::rgbx;
        else
            return false;
    } else {
        return false;
    }
    if (type == Dds::bc7)
        return bc7 && out.allocate(w, h, mips, ImageFormat::bc7) && read(file, out.pixels.get(), out.bytes);

    const bool block = type >= Dds::bc1;
    const bool makeMips = !block && mips == 1;
    if (!out.allocate(w, h, makeMips ? mip_count(w, h) : mips, ImageFormat::rgba))
        return false;
    auto *dest = out.pixels.get();
    // DXT rows are at most 32 KiB, as are padded 32-bit-pixel rows.
    std::array<uint8_t, kMaxSide * 4> row;
    for (uint32_t i = 0, mw = w, mh = h; i < mips; ++i, mw = std::max(1u, mw / 2), mh = std::max(1u, mh / 2)) {
        const size_t stride = mw * 4;
        if (block) {
            const unsigned step = type == Dds::bc1 ? 8 : 16;
            for (unsigned y = 0; y < mh; y += 4) {
                if (!read(file, row.data(), ((mw + 3) / 4) * step))
                    return false;
                for (unsigned x = 0; x < mw; x += 4)
                    decompress_block(type, row.data() + (x / 4) * step, std::min(4u, mw - x),
                                     std::min(4u, mh - y), dest + y * stride + x * 4, stride);
            }
        } else if (type != Dds::bgr) {
            if (!read(file, dest, stride * mh))
                return false;
            if (type != Dds::rgba) {
                for (auto *p = dest, *end = dest + stride * mh; p != end; p += 4) {
                    if (type == Dds::bgra || type == Dds::bgrx)
                        std::swap(p[0], p[2]);
                    if (type == Dds::bgrx || type == Dds::rgbx)
                        p[3] = 255;
                }
            }
        } else {
            for (unsigned y = 0; y < mh; ++y) {
                // Match upstream: rows in its legacy 24-bit DDS files are packed.
                if (!read(file, row.data(), mw * 3))
                    return false;
                uint8_t *p = dest + y * stride;
                for (unsigned x = 0; x < mw; ++x, p += 4) {
                    p[0] = row[x * 3 + 2];
                    p[1] = row[x * 3 + 1];
                    p[2] = row[x * 3];
                    p[3] = 255;
                }
            }
        }
        dest += stride * mh;
    }
    if (makeMips)
        generate_mips(out);
    return true;
}

void big32(uint8_t *out, uint32_t val)
{
    for (unsigned i = 0; i < 4; ++i)
        out[i] = static_cast<uint8_t>(val >> ((3 - i) * 8));
}

bool chunk(FILE *file, const char *type, const uint8_t *data, unsigned bytes)
{
    uint8_t size[4], crc[4];
    big32(size, bytes);
    auto hash = crc32(0, reinterpret_cast<const uint8_t *>(type), 4);
    if (bytes)
        hash = crc32(hash, data, bytes);
    big32(crc, hash);
    return write(file, size, 4) && write(file, type, 4) &&
        (!bytes || write(file, data, bytes)) && write(file, crc, 4);
}

} // namespace

uint32_t mip_count(uint32_t w, uint32_t h)
{
    uint32_t count = 0;
    for (auto size = std::max(w, h); size; size >>= 1)
        ++count;
    return count;
}

size_t level_bytes(uint32_t w, uint32_t h, ImageFormat format)
{
    return format == ImageFormat::bc7 ? size_t((w + 3) / 4) * ((h + 3) / 4) * 16 : size_t(w) * h * 4;
}

bool Image::allocate(uint32_t width, uint32_t height, uint32_t count, ImageFormat type)
{
    if (!width || !height || width > kMaxSide || height > kMaxSide || width * height > kMaxPixels ||
        !count || count > mip_count(width, height))
        return false;
    size_t size = 0;
    for (uint32_t i = 0, mw = width, mh = height; i < count; ++i, mw = std::max(1u, mw / 2), mh = std::max(1u, mh / 2))
        size += level_bytes(mw, mh, type);
    auto data = std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[size]);
    if (!data)
        return false;
    pixels = std::move(data);
    w = width;
    h = height;
    levels = count;
    format = type;
    bytes = size;
    return true;
}

void generate_mips(Image &image)
{
    const uint8_t *src = image.pixels.get();
    uint32_t w = image.w, h = image.h;
    for (uint32_t i = 1; i < image.levels; ++i) {
        auto *dst = image.pixels.get() + (src - image.pixels.get()) + size_t(w) * h * 4;
        const auto nextW = std::max(1u, w / 2), nextH = std::max(1u, h / 2);
        const auto dx = w == 1 ? 0u : 4u, dy = h == 1 ? 0u : w * 4;
        for (uint32_t y = 0; y < nextH; ++y) {
            for (uint32_t x = 0; x < nextW; ++x) {
                const auto *s = src + (size_t(y * 2) * w + x * 2) * 4;
                for (unsigned c = 0; c < 4; ++c)
                    *dst++ = uint8_t((s[c] + s[c + dx] + s[c + dy] + s[c + dy + dx] + 2) / 4);
            }
        }
        src = dst - size_t(nextW) * nextH * 4;
        w = nextW;
        h = nextH;
    }
}

void set_bitmap_decoder(BitmapDecoder decode) { decode_bitmap = decode; }

bool load_image(const std::string &path, const std::string &cache, bool dds, bool bc7, Image &out)
{
    if (!cache.empty() && cached(cache, out))
        return true;
    out = {};
    if (!(dds ? decode_dds(path, bc7, out) : decode_bitmap && decode_bitmap(path, out)))
        return false;
    if (!cache.empty() && out.format == ImageFormat::rgba)
        cache_image(cache, out);
    return true;
}

bool write_dump(const std::string &path, const uint32_t *pixels, uint32_t w, uint32_t h)
{
    const std::string temp = path + ".tmp";
    FILE *file = std::fopen(temp.c_str(), "wb");
    if (!file)
        return false;
    const uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t header[13] = {0, 0, 0, 0, 0, 0, 0, 0, 8, 6};
    big32(header, w);
    big32(header + 4, h);
    bool ok = write(file, signature, sizeof(signature)) && chunk(file, "IHDR", header, sizeof(header));
    z_stream z{};
    if (ok && deflateInit(&z, Z_BEST_SPEED) == Z_OK) {
        std::array<uint8_t, kMaxSide * 4 + 1> row;
        std::array<uint8_t, 32768> data;
        row[0] = 0;
        z.next_out = data.data();
        z.avail_out = data.size();
        for (uint32_t y = 0; ok && y <= h; ++y) {
            if (y < h) {
                for (uint32_t x = 0; x < w; ++x) {
                    const uint32_t p = gstex::alpha_to_unorm(*pixels++);
                    std::memcpy(row.data() + 1 + x * 4, &p, sizeof(p));
                }
                z.next_in = row.data();
                z.avail_in = w * 4 + 1;
            }
            int status;
            do {
                status = deflate(&z, y < h ? Z_NO_FLUSH : Z_FINISH);
                ok = status == Z_OK || status == Z_STREAM_END;
                if (ok && (!z.avail_out || status == Z_STREAM_END)) {
                    ok = chunk(file, "IDAT", data.data(), data.size() - z.avail_out);
                    z.next_out = data.data();
                    z.avail_out = data.size();
                }
            } while (ok && (z.avail_in || (y == h && status != Z_STREAM_END)));
        }
        deflateEnd(&z);
    } else {
        ok = false;
    }
    return finish(file, temp, path, ok && chunk(file, "IEND", nullptr, 0));
}

} // namespace android_textures
