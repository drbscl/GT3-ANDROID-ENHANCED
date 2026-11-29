#include "gles_sprite_executor.h"

#include "engine/pgl/native/pgl_state_prim.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sys/system_properties.h>

namespace {
constexpr int kWidth = 64, kHeight = 32;
constexpr uint32_t kTextureBlock = gstex::GS_PAGE_BLOCKS;
constexpr uint32_t kPsm = pgl::gs::PSMCT32;
using Pixel = std::array<uint8_t, 4>;
using Image = std::array<Pixel, kWidth * kHeight>;
constexpr std::array<Pixel, 8> kTexture{{
    {224, 24, 40, 128}, {43, 190, 38, 128}, {20, 52, 221, 128}, {221, 193, 21, 128},
    {36, 210, 218, 128}, {197, 36, 166, 128}, {235, 119, 32, 128}, {182, 201, 229, 128},
}};

class EglPbuffer {
public:
    bool open()
    {
        display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display_ == EGL_NO_DISPLAY || !eglInitialize(display_, nullptr, nullptr))
            return failed("initialize EGL");
        const EGLint configAttrs[]{EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
                                  EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        EGLConfig config;
        EGLint count;
        if (!eglChooseConfig(display_, configAttrs, &config, 1, &count) || count == 0)
            return failed("choose an ES 3 RGBA8 pbuffer config");
        const EGLint surfaceAttrs[]{EGL_WIDTH, kWidth, EGL_HEIGHT, kHeight, EGL_NONE};
        surface_ = eglCreatePbufferSurface(display_, config, surfaceAttrs);
        if (surface_ == EGL_NO_SURFACE)
            return failed("create pbuffer");
        const EGLint contextAttrs[]{EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, contextAttrs);
        if (context_ == EGL_NO_CONTEXT)
            return failed("create ES 3 context");
        if (!eglMakeCurrent(display_, surface_, surface_, context_))
            return failed("make ES 3 context current");
        return true;
    }

    ~EglPbuffer()
    {
        if (display_ == EGL_NO_DISPLAY)
            return;
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context_ != EGL_NO_CONTEXT)
            eglDestroyContext(display_, context_);
        if (surface_ != EGL_NO_SURFACE)
            eglDestroySurface(display_, surface_);
        eglTerminate(display_);
    }

private:
    static bool failed(const char *operation)
    {
        std::fprintf(stderr, "%s failed (EGL 0x%04x)\n", operation, eglGetError());
        return false;
    }

    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
};

template<class T>
void append(pglr::CmdList &list, pglr::CmdType type, const T &command)
{
    std::memcpy(list.add(type, sizeof(command)), &command, sizeof(command));
}

uint32_t float_bits(float value)
{
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

uint64_t st(float s, float t) { return float_bits(s) | (uint64_t(float_bits(t)) << 32); }
uint64_t rgbaq(float q) { return 0x80808080u | (uint64_t(float_bits(q)) << 32); }
uint64_t xyzf(int x, int y) { return uint64_t(x * 16) | (uint64_t(y * 16) << 16) | (0xffull << 56); }

using SmokeStrip = std::array<uint64_t, 12>;
SmokeStrip smoke_quad(int left, int top, int right, int bottom, float rightQ)
{
    // T173 emitStrip: one REGLIST tag, RGBAQ ST XYZF3 ST XYZF3 RGBAQ ST XYZF2 ST XYZF2.
    // The left edge seeds the strip (no kick). Each right-edge vertex kicks one triangle.
    return {(10ull << 60) | (1ull << 58) | 0x8001, 0x42424242421C2C21ull,
            rgbaq(1), st(0, 0), xyzf(left, top), st(0, 1), xyzf(left, bottom),
            rgbaq(rightQ), st(rightQ, 0), xyzf(right, top), st(rightQ, rightQ), xyzf(right, bottom)};
}

struct alignas(16) GifPacket {
    uint64_t prim[4];
    SmokeStrip first, second;
};

void write_reg(pglr::CmdList &list, unsigned reg, uint64_t value)
{
    append(list, pglr::CMD_AD, pglr::CmdAd{reg, 0, value});
}

void setup_target(pglr::CmdList &list, uint32_t framePage)
{
    append(list, pglr::CMD_TARGET,
           pglr::CmdTarget{framePage * gstex::GS_PAGE_BLOCKS, 1, kPsm, kWidth, kHeight, 0, 0});
    write_reg(list, 0x4c, framePage | (1ull << 16)); // FRAME: FBW=1, PSMCT32
    write_reg(list, 0x40, (uint64_t(kWidth - 1) << 16) | (uint64_t(kHeight - 1) << 48)); // SCISSOR
    write_reg(list, 0x14, 0); // TEX1: point, no mipmaps
    write_reg(list, 0x08, 5); // CLAMP: clamp S and T
    write_reg(list, 0x46, 1); // COLCLAMP: on
    write_reg(list, 0x1a, 1); // PRMODECONT: attributes from PRIM
}

bool read_display(Image &pixels, const char *name)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        std::fprintf(stderr, "%s: display readback failed (GL 0x%04x)\n", name, error);
        return false;
    }
    return true;
}

bool submit_read(GlesSpriteExecutor &executor, const pglr::CmdList &list, uint32_t framePage,
                 Image &pixels, const char *name)
{
    // The executor uses a 640x448 reference picture; this keeps the fixture at 1:1 GS pixels.
    if (!executor.submit(list, nullptr, 640, 448, 100)) {
        std::fprintf(stderr, "%s: GLES submit rejected (see GT3 logcat)\n", name);
        return false;
    }
    GlesRenderTarget::Rect source;
    if (!executor.blit_display(framePage * gstex::GS_PAGE_BLOCKS, kPsm, 0, 0, kWidth, kHeight,
                               {0, 0, kWidth, kHeight}, source)) {
        std::fprintf(stderr, "%s: display blit failed (see GT3 logcat)\n", name);
        return false;
    }
    return read_display(pixels, name);
}

bool expect_pixel(const Image &image, const char *name, int x, int y, Pixel expected)
{
    const Pixel actual = image[(kHeight - 1 - y) * kWidth + x]; // probes use GS top-left coordinates
    if (actual == expected)
        return true;
    std::fprintf(stderr, "%s: pixel (%d,%d) got RGBA %d,%d,%d,%d; expected %d,%d,%d,%d\n",
                 name, x, y, actual[0], actual[1], actual[2], actual[3],
                 expected[0], expected[1], expected[2], expected[3]);
    return false;
}

bool test_smoke(GlesSpriteExecutor &executor, uint32_t framePage, const char *name, bool varyingQ)
{
    pglr::CmdList list;
    setup_target(list, framePage);
    append(list, pglr::CMD_UPLOAD, pglr::CmdUpload{kTextureBlock, 1, kPsm, 0, 0, 4, 2, kTexture.data()});
    write_reg(list, 0x06, gstex::Tex0{kTextureBlock, 1, kPsm, 2, 1, 1}.encode()); // 4x2 RGBA, MODULATE
    constexpr uint64_t prim = 4 | pgl::prim::PRIM_TME; // triangle strip, ST rather than UV
    const GifPacket packet{{(1ull << 60) | 0x8001, 0x0e, prim, 0x00}, // PACKED A+D: PRIM
                           smoke_quad(4, 3, 24, 17, 1), smoke_quad(38, 11, 58, 27, varyingQ ? 4 : 1)};
    Image image;
    append(list, pglr::CMD_GIF, pglr::CmdGif{&packet, sizeof(packet) / 16, 0});
    if (!submit_read(executor, list, framePage, image, name))
        return false;

    // Interior samples from both triangles of both strips, away from edges and texel boundaries.
    // At x=41,46,52 the second strip's horizontal interpolants are .15,.4,.7.
    // S/Q maps these to ~1.66,2.91,3.61 texels with Q=1..4, vs .6,1.6,2.8 with Q=1.
    struct Probe { int x, y, texel; };
    const Probe probes[]{{7, 6, 0}, {16, 6, 2}, {11, 14, 5}, {21, 14, 7},
                         {41, 14, varyingQ ? 1 : 0}, {46, 14, varyingQ ? 2 : 1}, {52, 23, varyingQ ? 7 : 6}};
    bool ok = true;
    for (const auto &probe : probes)
        ok = expect_pixel(image, name, probe.x, probe.y, kTexture[probe.texel]) && ok;
    // A kick on either seed of the second strip would bridge the two quads.
    for (int y = 0; y < kHeight; ++y)
        for (int x = 25; x <= 37; ++x)
            if (!expect_pixel(image, name, x, y, {}))
                return false;
    if (ok)
        std::printf("PASS: %s\n", name);
    return ok;
}

void write_texel(pglr::CmdList &list, const gstex::Tex0 &texture, const Pixel &color)
{
    append(list, pglr::CMD_UPLOAD, pglr::CmdUpload{texture.tbp0, texture.tbw, kPsm, 0, 0, 1, 1, color.data()});
}

void draw_texel_patch(pglr::CmdList &list, const gstex::Tex0 &texture, int x, int y,
                      int width, int height, int texelX = 0, bool abe = false)
{
    using namespace pgl::prim;
    struct Sprite {
        pglr::CmdPrim command;
        GsVertex vertices[2];
    };
    static_assert(offsetof(Sprite, vertices) == sizeof(pglr::CmdPrim));
    write_reg(list, 0x06, texture.encode());
    const auto vertex = [texelX](int px, int py, bool kick) {
        // Keep pixel centers off raster edges after the renderer's GS pixel-center bias.
        return GsVertex{uint16_t(px * 16 - 8), uint16_t(py * 16 - 8), 0, 255, 0x80808080u,
                        uint16_t(texelX * 16 + 8), 8, kick};
    };
    const uint32_t prim = PRIM_SPRITE | PRIM_TME | PRIM_FST | (abe ? PRIM_ABE : 0);
    append(list, pglr::CMD_PRIM,
           Sprite{{prim, 0, 2}, {vertex(x, y, false), vertex(x + width, y + height, true)}});
}

void draw_texel(pglr::CmdList &list, const gstex::Tex0 &texture, int x, int y, int texelX = 0, bool abe = false)
{
    draw_texel_patch(list, texture, x, y, 1, 1, texelX, abe);
}

bool test_integer_blend(GlesSpriteExecutor &executor)
{
    constexpr uint32_t framePage = 7;
    constexpr gstex::Tex0 dstTex{2048, 1, kPsm, 0, 0, 1};
    constexpr gstex::Tex0 lowTex{2049, 1, kPsm, 0, 0, 1};
    constexpr gstex::Tex0 highTex{2050, 1, kPsm, 0, 0, 1};
    constexpr Pixel dst{24, 201, 120, 96}, low{254, 100, 3, 65}, high{193, 100, 5, 193};
    constexpr uint64_t sourceOnly = (2 << 2) | (2 << 6); // (Cs - 0) * As / 128 + 0
    constexpr uint64_t withDestination = (1 << 2) | (1 << 4) | (1 << 6); // (Cs - Cd) * Ad / 128 + Cd
    constexpr int y = 8;
    pglr::CmdList list;
    setup_target(list, framePage);
    write_texel(list, dstTex, dst);
    write_texel(list, lowTex, low);
    write_texel(list, highTex, high);
    draw_texel(list, lowTex, 1, y);
    draw_texel(list, highTex, 2, y);
    for (int x = 3; x <= 7; ++x)
        draw_texel(list, dstTex, x, y);

    write_reg(list, 0x49, 0); // PABE off: blend even when As < 128
    write_reg(list, 0x42, sourceOnly); // ALPHA_1
    draw_texel(list, lowTex, 4, y, 0, true);
    draw_texel(list, highTex, 5, y, 0, true);
    write_reg(list, 0x42, withDestination);
    draw_texel(list, highTex, 6, y, 0, true);
    write_reg(list, 0x42, sourceOnly);
    write_reg(list, 0x49, 1); // PABE on: same low-alpha source must bypass blending
    draw_texel(list, lowTex, 7, y, 0, true);
    write_reg(list, 0x49, 0);

    Image image;
    constexpr char name[] = "GS integer alpha blending";
    if (!submit_read(executor, list, framePage, image, name))
        return false;
    struct Probe { const char *name; Pixel expected; };
    constexpr Probe probes[]{
        {"unblended low-alpha source", low},
        {"unblended high-alpha source", high},
        {"unblended destination", dst},
        // RGB products are shifted by 7, not rounded; the alpha byte stays As.
        {"source-only blend with PABE off", {128, 50, 1, 65}},
        {"source-only saturation", {255, 150, 7, 193}},
        // (169, -101, -115) * 96, arithmetic shift by 7, then add (24, 201, 120).
        {"destination RGB and alpha blend", {150, 125, 33, 193}},
        {"source-only bypass with PABE on", low},
    };
    bool ok = true;
    for (size_t i = 0; i < std::size(probes); ++i)
        ok = expect_pixel(image, probes[i].name, int(i) + 1, y, probes[i].expected) && ok;
    if (ok)
        std::printf("PASS: %s (source-only, destination-dependent, PABE)\n", name);
    return ok;
}

bool test_destination_alpha_mask(GlesSpriteExecutor &executor)
{
    constexpr uint32_t framePage = 100;
    constexpr gstex::Tex0 lowTex{2051, 1, kPsm, 0, 0, 1}, highTex{2052, 1, kPsm, 0, 0, 1};
    constexpr gstex::Tex0 patchTex{2053, 1, kPsm, 0, 0, 1}, maskTex{2054, 1, kPsm, 0, 0, 1};
    constexpr Pixel low{0x17, 0x2a, 0x69, 0x7f}, high{0xd4, 0xc1, 0x36, 0x80};
    constexpr Pixel patch{0xa9, 0x57, 0xde, 0x35}, maskedSource{0x42, 0xeb, 0x81, 0xe3};
    constexpr uint64_t date = 1ull << 14, datm = 1ull << 15;
    constexpr uint32_t fbmsk = 0xdaa500f0; // Preserve selected R, B and A bits; write all of G.
    constexpr int left = 11, top = 7;
    pglr::CmdList list;
    setup_target(list, framePage);
    write_reg(list, 0x47, 0); // TEST_1: all tests off
    write_texel(list, lowTex, low);
    write_texel(list, highTex, high);
    write_texel(list, patchTex, patch);
    write_texel(list, maskTex, maskedSource);
    for (int x = 0; x < 4; x += 2) {
        draw_texel_patch(list, lowTex, left + x, top, 1, 2);
        draw_texel_patch(list, highTex, left + x + 1, top, 1, 2);
    }
    write_reg(list, 0x47, date); // DATE passes when destination alpha bit 7 equals DATM.
    draw_texel_patch(list, patchTex, left, top, 2, 2);
    write_reg(list, 0x47, date | datm);
    draw_texel_patch(list, patchTex, left + 2, top, 2, 2);

    write_reg(list, 0x47, 0);
    write_reg(list, 0x4c, framePage | (1ull << 16) | (uint64_t(fbmsk) << 32));
    // Keep the first row as a DATE-only control. The second row mixes bits from both
    // the newly written patch and the rejected pixels, without a submit/blit boundary.
    draw_texel_patch(list, maskTex, left, top + 1, 4, 1);

    Image image;
    constexpr char name[] = "GS destination alpha test and partial FBMSK";
    if (!submit_read(executor, list, framePage, image, name))
        return false;
    constexpr Pixel afterDate[]{patch, high, low, patch};
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            Pixel expected{};
            if (x >= left && x < left + 4 && (y == top || y == top + 1)) {
                expected = afterDate[x - left];
                if (y == top + 1) {
                    for (size_t c = 0; c < expected.size(); ++c) {
                        const auto mask = uint8_t(fbmsk >> (8 * c));
                        expected[c] = (expected[c] & mask) | (maskedSource[c] & ~mask);
                    }
                }
            }
            if (!expect_pixel(image, name, x, y, expected))
                return false;
        }
    }
    std::printf("PASS: %s\n", name);
    return true;
}

bool test_alpha_to_depth(GlesSpriteExecutor &executor)
{
    using namespace pgl::prim;
    namespace gs = pgl::gs;
    constexpr uint32_t framePage = 101, depthPage = 102;
    constexpr uint64_t frame = framePage | (1ull << 16); // FRAME: FBW=1, PSMCT32
    constexpr uint64_t zbuf = depthPage | (1ull << 24); // ZBUF: PSMZ24
    constexpr uint64_t zAlways = (1ull << 16) | (uint64_t(gs::Ztst::Always) << 17);
    constexpr uint64_t zGreater = (1ull << 16) | (uint64_t(gs::Ztst::Greater) << 17);
    constexpr uint64_t alphaNotZero = 1ull | (uint64_t(gs::Atst::NotEqual) << 1); // AREF=0, AFAIL=KEEP
    constexpr gstex::Tex0 self{framePage * gstex::GS_PAGE_BLOCKS, 1, kPsm, 6, 5, 1};
    constexpr int left = 13, top = 9, width = 4, height = 2;
    constexpr Pixel seed[height + 1][width + 1]{
        {{35, 94, 207, 0}, {17, 84, 106, 0x80}, {73, 42, 168, 0}, {89, 129, 21, 1}, {102, 11, 144, 0}},
        {{41, 12, 156, 0x7f}, {52, 255, 140, 0}, {77, 63, 130, 1}, {80, 104, 50, 0}, {121, 76, 99, 0x7f}},
        {{5, 20, 80, 0}, {102, 56, 70, 0x80}, {190, 116, 39, 0}, {201, 32, 27, 0x7f}, {151, 61, 62, 0}},
    };
    constexpr Pixel probe{225, 135, 47, 211};
    constexpr uint32_t seedZ = 0x200000, probeZ = 0x600000, alphaZ = 0xa00000;

    pglr::CmdList list;
    const auto draw = [&](int x, int y, int w, int h, uint32_t z, Pixel color, bool textured = false) {
        struct Sprite {
            pglr::CmdPrim command;
            GsVertex vertices[2];
        };
        static_assert(offsetof(Sprite, vertices) == sizeof(pglr::CmdPrim));
        const uint32_t rgba = uint32_t(color[0]) | (uint32_t(color[1]) << 8) |
                              (uint32_t(color[2]) << 16) | (uint32_t(color[3]) << 24);
        const auto vertex = [&](int px, int py, bool kick) {
            // Draw on integer pixel bounds after the GS pixel-center bias.
            // The textured pass samples one texel right and down from each pixel.
            return GsVertex{uint16_t(px * 16 - 8), uint16_t(py * 16 - 8), z, 255, rgba,
                            uint16_t((px + 1) * 16), uint16_t((py + 1) * 16), kick};
        };
        const uint32_t prim = PRIM_SPRITE | (textured ? PRIM_TME | PRIM_FST : 0);
        append(list, pglr::CMD_PRIM,
               Sprite{{prim, 0, 2}, {vertex(x, y, false), vertex(x + w, y + h, true)}});
    };
    const auto verify = [&](const char *stage, bool probed) {
        Image image;
        if (!submit_read(executor, list, framePage, image, stage))
            return false;
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const int px = x - left, py = y - top;
                Pixel expected{};
                if (px >= 0 && px <= width && py >= 0 && py <= height) {
                    const bool raised = px < width && py < height && seed[py + 1][px + 1][3] != 0;
                    expected = probed && !raised ? probe : seed[py][px];
                }
                if (!expect_pixel(image, stage, x, y, expected))
                    return false;
            }
        }
        return true;
    };

    setup_target(list, framePage);
    write_reg(list, 0x4e, zbuf);
    write_reg(list, 0x47, zAlways);
    for (int y = 0; y <= height; ++y)
        for (int x = 0; x <= width; ++x)
            draw(left + x, top + y, 1, 1, seedZ, seed[y][x]);
    if (!verify("GS alpha-to-depth: initial color", false))
        return false;

    // T131 write_alpha_depth: point-sample the frame itself, write Z on
    // nonzero source alpha, and keep all 32 bits of the destination color.
    list.clear();
    write_reg(list, 0x06, self.encode()); // RGBA MODULATE; vertex 0x80 preserves every texture byte
    write_reg(list, 0x4c, frame | (0xffffffffull << 32));
    write_reg(list, 0x47, zAlways | alphaNotZero);
    draw(left, top, width, height, alphaZ, {0x80, 0x80, 0x80, 0x80}, true);
    if (!verify("GS alpha-to-depth: color unchanged", false))
        return false;

    list.clear();
    write_reg(list, 0x4c, frame);
    write_reg(list, 0x4e, zbuf | (1ull << 32)); // The probe tests depth without modifying it.
    write_reg(list, 0x47, zGreater);
    draw(left, top, width + 1, height + 1, probeZ, probe);
    if (!verify("GS alpha-to-depth: competing depth draw", true))
        return false;

    std::printf("PASS: GS alpha-to-depth self-read (exact alpha test, unchanged RGBA)\n");
    return true;
}

// Leave a border so none of the one-pixel sprites depend on viewport clipping.
constexpr int cell_x(int i) { return 1 + i % (kWidth - 2); }
constexpr int cell_y(int i) { return 1 + i / (kWidth - 2); }

template<size_t N>
std::array<Pixel, N> texture_colors()
{
    std::array<Pixel, N> colors;
    for (size_t i = 0; i < N; ++i)
        colors[i] = {uint8_t(i), uint8_t(32 + i / 256), uint8_t(173 - i), 128};
    return colors;
}

bool test_working_set(GlesSpriteExecutor &executor)
{
    constexpr int count = 1056, restored = 17, changed = 1037;
    static_assert(cell_y(count - 1) < kHeight - 1);
    const auto colors = texture_colors<count>();
    constexpr Pixel rewrite{248, 217, 67, 128};
    const auto texture = [](int i) { return gstex::Tex0{256u + unsigned(i), 1, kPsm, 0, 0, 1}; };
    for (int pass = 0; pass < 2; ++pass) {
        const auto framePage = uint32_t(3 + pass);
        const char *name = pass ? "resident TEX0 working set, reverse pass after rewrites"
                                : "resident TEX0 working set, initial pass";
        pglr::CmdList list;
        setup_target(list, framePage);
        if (pass == 0) {
            for (int i = 0; i < count; ++i)
                write_texel(list, texture(i), colors[i]);
        } else {
            write_texel(list, texture(restored), rewrite);
            write_texel(list, texture(restored), colors[restored]);
            write_texel(list, texture(changed), rewrite);
        }
        for (int cell = 0; cell < count; ++cell) {
            const int i = pass ? count - 1 - cell : cell;
            draw_texel(list, texture(i), cell_x(cell), cell_y(cell));
        }

        Image image;
        if (!submit_read(executor, list, framePage, image, name))
            return false;
        for (int cell = 0; cell < count; ++cell) {
            const int i = pass ? count - 1 - cell : cell;
            if (!expect_pixel(image, name, cell_x(cell), cell_y(cell), pass && i == changed ? rewrite : colors[i]))
                return false;
        }
    }
    std::printf("PASS: 1056 resident TEX0 textures, two passes with restore and change\n");
    return true;
}

bool test_snapshot_aliases(GlesSpriteExecutor &executor)
{
    // 65 views of 256 KiB apiece exceed the 16 MiB raw snapshot budget.
    // The views overlap in VRAM and only their first texels need uploads.
    constexpr int count = 65;
    const auto colors = texture_colors<count>();
    const auto view = [](int i) {
        return gstex::Tex0{4096 + unsigned(i) * gstex::GS_PAGE_BLOCKS, 4, kPsm, 8, 8, 1};
    };
    pglr::CmdList list;
    Image image;
    constexpr char initial[] = "raw snapshot aliases, pressure pass";
    setup_target(list, 5);
    for (int i = 0; i < count; ++i)
        write_texel(list, view(i), colors[i]);
    for (int i = 0; i < count; ++i)
        draw_texel(list, view(i), cell_x(i), cell_y(i));
    if (!submit_read(executor, list, 5, image, initial))
        return false;
    for (int i = 0; i < count; ++i)
        if (!expect_pixel(image, initial, cell_x(i), cell_y(i), colors[i]))
            return false;

    list.clear();
    setup_target(list, 6);
    constexpr Pixel rewrite{245, 67, 202, 128};
    write_texel(list, view(0), rewrite);
    write_texel(list, view(0), colors[0]);
    write_texel(list, view(1), rewrite);
    // At CT32 page width 64, the second page of view 0 is the first page of view 1.
    draw_texel(list, view(0), 1, 1);
    draw_texel(list, view(0), 2, 1, 64);
    draw_texel(list, view(1), 3, 1);
    draw_texel(list, view(count - 1), 4, 1);
    constexpr char revisit[] = "raw snapshot aliases, restored and shared texels";
    if (!submit_read(executor, list, 6, image, revisit) ||
        !expect_pixel(image, revisit, 1, 1, colors[0]) ||
        !expect_pixel(image, revisit, 2, 1, rewrite) ||
        !expect_pixel(image, revisit, 3, 1, rewrite) ||
        !expect_pixel(image, revisit, 4, 1, colors.back()))
        return false;
    std::printf("PASS: raw snapshot aliases, restored and shared texels after budget pressure\n");
    return true;
}

bool test_indexed_palette_reload(GlesSpriteExecutor &executor)
{
    constexpr gstex::Tex0 primary{8192, 2, gstex::PSMT4, 1, 0, 1, 0, 8224, kPsm, 0, 0, 1};
    auto alternate = primary;
    alternate.cbp = 8256;
    constexpr uint8_t indices = 0xc3; // PSMT4: texels 0 and 1 have indices 3 and 12.
    constexpr Pixel original{209, 35, 84, 71}, rewrite{46, 175, 231, 163};
    constexpr Pixel stable{64, 97, 137, 128}, other{186, 101, 23, 219};
    // CT32 CSM1 for PSMT4 uploads 16 palette entries in an 8 x 2 rectangle.
    constexpr auto palette = [](Pixel entry3, Pixel entry12) {
        std::array<Pixel, 16> entries{};
        entries[3] = entry3;
        entries[12] = entry12;
        return entries;
    };
    constexpr auto primaryColors = palette(original, stable);
    constexpr auto alternateColors = palette({}, other);
    constexpr int row = 8;
    for (unsigned pass = 0; pass < 2; ++pass) {
        const uint32_t framePage = 8 + pass;
        const char *name = pass ? "indexed CSM1 palette, CLD=1 after rewrite"
                                : "indexed CSM1 palette, repeated CLD=1 and CBP switch";
        pglr::CmdList list;
        setup_target(list, framePage);
        if (pass == 0) {
            append(list, pglr::CMD_UPLOAD,
                   pglr::CmdUpload{primary.tbp0, primary.tbw, primary.psm, 0, 0, 2, 1, &indices});
            append(list, pglr::CMD_UPLOAD, pglr::CmdUpload{primary.cbp, 1, kPsm, 0, 0, 8, 2, primaryColors.data()});
            append(list, pglr::CMD_UPLOAD, pglr::CmdUpload{alternate.cbp, 1, kPsm, 0, 0, 8, 2, alternateColors.data()});
        } else {
            // Only entry 3 changes; the indexed texture and its TEX0 are unchanged.
            append(list, pglr::CMD_UPLOAD, pglr::CmdUpload{primary.cbp, 1, kPsm, 3, 0, 1, 1, rewrite.data()});
        }
        draw_texel(list, primary, 2, row);
        draw_texel(list, primary, 1, row, 1);
        draw_texel(list, alternate, 3, row, 1);
        draw_texel(list, primary, 4, row, 1); // Leave this same TEX0 selected for the next pass.

        Image image;
        if (!submit_read(executor, list, framePage, image, name))
            return false;
        const Pixel expectedRow[]{stable, pass ? rewrite : original, other, stable};
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x)
                if (!expect_pixel(image, name, x, y, y == row && x >= 1 && x <= 4 ? expectedRow[x - 1] : Pixel{}))
                    return false;
    }
    std::printf("PASS: indexed CSM1 palette reload and CBP switch (only the rewritten entry changes)\n");
    return true;
}

void append_model_triangle(gt3vif::Mesh &mesh, float x, float y, uint32_t firstCorner,
                           const Pixel &color, float morphShift = 0, const Pixel &morphColor = {})
{
    gt3vif::Batch batch{};
    batch.firstVertex = uint32_t(mesh.vertices.size());
    batch.vertexCount = 9;
    batch.firstIndex = uint32_t(mesh.indices.size());
    batch.indexCount = 3;
    batch.prim = gt3vif::PRIM_TRIANGLE;
    gt3vif::Vertex vertex{};
    vertex.pos[0] = x;
    vertex.pos[1] = y;
    vertex.pos2[0] = x + morphShift;
    vertex.pos2[1] = y;
    std::memcpy(vertex.rgba, color.data(), color.size());
    std::memcpy(vertex.rgba2, morphColor.data(), morphColor.size());
    // Unused vertices coincide at the first corner, so an incorrect vertex
    // base or a different corner range cannot produce the expected triangle.
    mesh.vertices.resize(batch.firstVertex + batch.vertexCount, vertex);
    auto *corners = mesh.vertices.data() + batch.firstVertex + firstCorner;
    corners[1].pos[0] += 12;
    corners[1].pos2[0] += 12;
    corners[2].pos[1] += 12;
    corners[2].pos2[1] += 12;
    // Match the executor's upload input: batch-relative, kicking vertex last.
    mesh.indices.insert(mesh.indices.end(), {firstCorner, firstCorner + 1, firstCorner + 2});
    mesh.batches.push_back(batch);
}

bool test_resident_geometry(GlesSprites &sprites)
{
    GlesRenderTarget target(false);
    constexpr char name[] = "resident model geometry";
    if (!target.resize(kWidth, kHeight)) {
        std::fprintf(stderr, "%s: GLES setup failed (see GT3 logcat)\n", name);
        return false;
    }
    gt3vif::Mesh retired, ordinary, survivor, replacement;
    retired.attribs = ordinary.attribs = replacement.attribs = gt3vif::ATTR_POS | gt3vif::ATTR_COLOR;
    survivor.attribs = retired.attribs | gt3vif::ATTR_MORPH;
    survivor.mode = gt3vif::FMT_MORPH_COLOR << 5;
    constexpr Pixel red{220, 30, 40, 160}, green{30, 210, 60, 128}, blue{40, 80, 220, 192};
    constexpr Pixel yellow{210, 170, 45, 144};
    append_model_triangle(retired, 4, 4, 0, red);
    append_model_triangle(ordinary, 4, 18, 3, yellow);
    append_model_triangle(survivor, 20, 4, 0, red, 0, red); // Not submitted.
    append_model_triangle(survivor, 38, 4, 3, {20, 180, 40, 128}, 12, {40, 240, 80, 128});
    append_model_triangle(replacement, 24, 18, 6, blue);

    PglrVu1 vu{};
    vu.m[0] = vu.m[5] = vu.m[10] = vu.m[15] = 1;
    vu.viewScale[0] = vu.viewScale[1] = 1;
    vu.viewCenter[2] = 0x800000; // Midrange GS Z24.
    const GlesSprites::View view{0, 0, kWidth, kHeight, kWidth, kHeight};
    const auto draw = [&](const GlesSprites::ModelGeometry &geometry, const gt3vif::Mesh &mesh, float morphWeight) {
        PglrModelPart part{};
        part.morphWeight = morphWeight;
        const GlesSprites::ModelDraw model{geometry, vu, part, view, GlesSprites::ModelLight::Unlit,
                                          0, gt3vif::modeFormat(mesh.mode)};
        const auto &batch = mesh.batches.back();
        sprites.draw_triangles(GL_TRIANGLES, batch.firstIndex, batch.indexCount, false, nullptr, {}, nullptr,
                               true, nullptr, nullptr, &model);
    };
    const auto clear = [&] {
        target.bind();
        glViewport(0, 0, kWidth, kHeight);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    };
    Image image;
    const auto verify = [&](const char *pass, Pixel oldPixel, Pixel newPixel) {
        constexpr GlesRenderTarget::Rect rect{0, 0, kWidth, kHeight};
        target.blit(0, rect, rect, GL_NEAREST);
        return read_display(image, pass) &&
               expect_pixel(image, pass, 7, 7, oldPixel) &&
               expect_pixel(image, pass, 7, 21, yellow) &&
               expect_pixel(image, pass, 50, 7, green) && // Inside the morphed triangle.
               expect_pixel(image, pass, 27, 21, newPixel) &&
               expect_pixel(image, pass, 23, 7, {}) && // The leading batch is skipped.
               expect_pixel(image, pass, 40, 7, {});   // Inside only the unmorphed triangle.
    };
    GlesSprites::ModelGeometry oldGeometry, ordinaryGeometry, survivorGeometry, newGeometry;
    if (!sprites.load_model_geometry(oldGeometry, retired) ||
        !sprites.load_model_geometry(ordinaryGeometry, ordinary) ||
        !sprites.load_model_geometry(survivorGeometry, survivor)) {
        std::fprintf(stderr, "%s: initial mesh upload failed (see GT3 logcat)\n", name);
        return false;
    }
    clear();
    draw(survivorGeometry, survivor, 0.5f);
    draw(oldGeometry, retired, 0);
    draw(ordinaryGeometry, ordinary, 0);
    if (!verify("resident model geometry, initial pass", red, {}))
        return false;

    oldGeometry.reset();
    if (!sprites.load_model_geometry(newGeometry, replacement)) {
        std::fprintf(stderr, "%s: replacement mesh upload failed (see GT3 logcat)\n", name);
        return false;
    }
    clear();
    draw(survivorGeometry, survivor, 0.5f);
    draw(newGeometry, replacement, 0);
    draw(ordinaryGeometry, ordinary, 0);
    if (!verify("resident model geometry, after retirement", {}, blue))
        return false;
    std::printf("PASS: %s (same-layout rebasing, offset batch, color/position morph, and retirement)\n", name);
    return true;
}

bool debug_enabled(const char *name)
{
    char value[PROP_VALUE_MAX]{};
    return __system_property_get(name, value) == 0 || std::strcmp(value, "0") != 0;
}

bool test_resident_fetch_depth(GlesSprites &sprites)
{
    constexpr char name[] = "resident coherent fetch blend with depth rejection";

    constexpr Pixel dst{24, 201, 120, 96}, src{193, 100, 5, 193};
    // (Cs - Cd) * Ad >> 7, then add Cd; alpha is written from Cs.
    constexpr GlesSprites::Blend blend{{0, 1, 1, 1, 0}, 0, 0, false};
    constexpr Pixel blended{150, 125, 33, 193};
    GlesRenderTarget target;
    gt3vif::Mesh destination, source;
    destination.attribs = source.attribs = gt3vif::ATTR_POS | gt3vif::ATTR_COLOR;
    append_model_triangle(destination, 8, 8, 0, dst);
    append_model_triangle(source, 8, 8, 0, src);
    append_model_triangle(source, 32, 8, 0, src);
    GlesSprites::ModelGeometry dstGeometry, srcGeometry;
    if (!target.resize(kWidth, kHeight) || !sprites.load_model_geometry(dstGeometry, destination) ||
        !sprites.load_model_geometry(srcGeometry, source)) {
        std::fprintf(stderr, "%s: depth target or mesh upload failed (see GT3 logcat)\n", name);
        return false;
    }

    using pgl::gs::AlphaGate;
    using pgl::gs::Compare;
    PglrVu1 vu{};
    vu.m[0] = vu.m[5] = vu.m[10] = vu.m[15] = 1;
    vu.viewScale[0] = vu.viewScale[1] = 1;
    const PglrModelPart part{};
    const GlesSprites::View view{0, 0, kWidth, kHeight, kWidth, kHeight};
    const auto draw = [&](const GlesSprites::ModelGeometry &geometry, const gt3vif::Mesh &mesh,
                          float x, float z, const GlesSprites::Alpha &alpha, const GlesSprites::Blend *equation) {
        vu.viewCenter[0] = x;
        vu.viewCenter[2] = z;
        const GlesSprites::ModelDraw model{geometry, vu, part, view, GlesSprites::ModelLight::Unlit,
                                          0, gt3vif::modeFormat(mesh.mode)};
        sprites.draw_triangles(GL_TRIANGLES, 0, GLsizei(mesh.indices.size()), false, nullptr, alpha,
                               equation, true, nullptr, nullptr, &model);
    };

    Image images[2];
    GLint programs[2]{};
    for (int pass = 0; pass < 2; ++pass) {
        const char *label = pass == 0 ? "resident coherent fetch (no gate)" : "resident coherent fetch (alpha gate)";
        target.bind();
        glViewport(0, 0, kWidth, kHeight);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glClearColor(0, 0, 0, 0);
        glClearDepthf(0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        draw(dstGeometry, destination, 0, 0x400000, {}, nullptr);
        draw(dstGeometry, destination, 24, 0xc00000, {}, nullptr);
        // At the same depth, the left source triangle passes and the right one is entirely behind Cd.
        draw(srcGeometry, source, 0, 0x800000, {pass == 0 ? AlphaGate::None : AlphaGate::Pass, Compare::Always},
             &blend);
        glGetIntegerv(GL_CURRENT_PROGRAM, &programs[pass]);
        constexpr GlesRenderTarget::Rect rect{0, 0, kWidth, kHeight};
        target.blit(0, rect, rect, GL_NEAREST);
        if (!read_display(images[pass], label))
            return false;
        for (int y = 10; y <= 12; ++y)
            for (int x = 10; x <= 12; ++x)
                if (!expect_pixel(images[pass], label, x, y, blended) ||
                    !expect_pixel(images[pass], label, x + 24, y, dst))
                    return false;
    }
    // A compile failure can silently fall back to the generic program. Do not count that as coverage.
    if (programs[0] == 0 || programs[1] == 0 ||
        (programs[0] != programs[1]) != debug_enabled("debug.gt3.fetch_early_depth")) {
        std::fprintf(stderr, "%s: early-depth program selection did not match the property (see GT3 logcat)\n", name);
        return false;
    }
    if (images[0] != images[1]) {
        std::fprintf(stderr, "%s: RGBA images differ between variants\n", name);
        return false;
    }
    std::printf("PASS: %s\n", name);
    return true;
}

bool test_resident_fetch_uploaded(GlesSprites &sprites)
{
    constexpr char name[] = "resident coherent fetch uploaded texture";
    constexpr Pixel low{24, 201, 120, 96}, high{24, 201, 120, 160};
    constexpr std::array<Pixel, 8> texels{{
        {0, 0, 0, 0}, {255, 255, 255, 255}, {32, 64, 192, 96}, {224, 192, 32, 224},
        {0, 0, 0, 0}, {255, 255, 255, 255}, {96, 128, 128, 96}, {160, 64, 96, 224},
    }};
    constexpr int xs[]{10, 11, 34, 35};
    // V=0.75 mixes the first and second rows with weight 1/4. Region repeat
    // maps S tap indices to 2 or 3; the minified triangle samples point.
    constexpr Pixel samples[]{{108, 110, 128, 144}, {68, 90, 160, 112}, texels[2], texels[3]};
    gt3vif::Mesh mesh;
    mesh.attribs = gt3vif::ATTR_POS | gt3vif::ATTR_COLOR | gt3vif::ATTR_ST;
    const auto triangle = [&](int x, float u, float du) {
        append_model_triangle(mesh, x, 8, 0, {});
        auto *corners = mesh.vertices.data() + mesh.batches.back().firstVertex;
        for (int i = 0; i < 3; ++i) {
            corners[i].st[0] = (u + (i == 1 ? 12 * du : 0)) / 4;
            corners[i].st[1] = 0.75f / 2;
        }
    };
    triangle(8, -0.875f, 0.5f); // S = 0.125, 0.625 at the probes
    triangle(32, -2.75f, 1.5f); // S = 0.25, 1.75

    GlesRenderTarget target(false);
    GlesSprites::ModelGeometry geometry;
    if (!target.resize(kWidth, kHeight) || !sprites.load_model_geometry(geometry, mesh)) {
        std::fprintf(stderr, "%s: target or mesh upload failed (see GT3 logcat)\n", name);
        return false;
    }
    PglrVu1 vu{};
    vu.m[0] = vu.m[5] = vu.m[10] = vu.m[15] = 1;
    vu.viewScale[0] = vu.viewScale[1] = 1;
    vu.viewCenter[2] = 0x800000;
    const PglrModelPart part{};
    const GlesSprites::View view{0, 0, kWidth, kHeight, kWidth, kHeight};
    const GlesSprites::ModelDraw model{geometry, vu, part, view, GlesSprites::ModelLight::Unlit,
                                      0, gt3vif::modeFormat(mesh.mode), 4, 2};

    GLuint id = 0;
    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());

    const bool fetchUploaded = debug_enabled("debug.gt3.fetch_uploaded");
    const bool ok = [&] {
        for (bool discard : {false, true}) {
            const char *label = discard ? "uploaded fetch (DATE and As)" : "uploaded fetch (Ad, no gate)";
            const GlesSprites::Blend blend{{0, 1, uint8_t(discard ? 0 : 1), 1, 0},
                                           0, 0, false, true, discard ? 1 : -1};
            const GlesSprites::Alpha alpha = discard ?
                GlesSprites::Alpha{pgl::gs::AlphaGate::Pass, pgl::gs::Compare::Greater, 120} : GlesSprites::Alpha{};

            Image expected{};
            for (int y = 10; y <= 11; ++y) {
                const Pixel dst = y == 10 ? low : high;
                auto *row = expected.data() + (kHeight - 1 - y) * kWidth;
                for (int x = 0; x < kWidth; ++x)
                    row[x] = dst;
                for (int i = 0; i < 4; ++i) {
                    const Pixel src = samples[i];
                    if (discard && (dst[3] < 128 || src[3] <= 120))
                        continue;
                    Pixel result = src;
                    for (int c = 0; c < 3; ++c) {
                        const int delta = (int(src[c]) - dst[c]) * (discard ? src[3] : dst[3]);
                        const int blended = dst[c] + (delta >= 0 ? delta : delta - 127) / 128;
                        result[c] = uint8_t(blended < 0 ? 0 : blended > 255 ? 255 : blended);
                    }
                    row[xs[i]] = result;
                }
            }

            GLint programs[2]{};
            for (int path = 0; path < 2; ++path) {
                GlesSprites::Texture texture{id, {3, 2, 1, 2, 0, 1}, 1, true, false, true, 0};
                // Force the generic sampler without changing effective taps: magnification
                // is below one texel/pixel, and minification is point.
                texture.anisotropy = path + 1;
                target.bind();
                glViewport(0, 0, kWidth, kHeight);
                glDisable(GL_SCISSOR_TEST);
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_STENCIL_TEST);
                glDisable(GL_BLEND);
                glDisable(GL_CULL_FACE);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glClearColor(0, 0, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                glEnable(GL_SCISSOR_TEST);
                for (int y = 10; y <= 11; ++y) {
                    glScissor(0, kHeight - 1 - y, kWidth, 1);
                    const Pixel dst = y == 10 ? low : high;
                    glClearColor(dst[0] / 255.0f, dst[1] / 255.0f, dst[2] / 255.0f, dst[3] / 255.0f);
                    glClear(GL_COLOR_BUFFER_BIT);
                }
                for (int x : {xs[0], xs[2]}) {
                    glScissor(x, kHeight - 12, 2, 2);
                    sprites.draw_triangles(GL_TRIANGLES, 0, GLsizei(mesh.indices.size()), false, &texture,
                                           alpha, &blend, true, nullptr, nullptr, &model);
                }
                glGetIntegerv(GL_CURRENT_PROGRAM, &programs[path]);
                glDisable(GL_SCISSOR_TEST);
                constexpr GlesRenderTarget::Rect rect{0, 0, kWidth, kHeight};
                target.blit(0, rect, rect, GL_NEAREST);
                Image image;
                if (!read_display(image, label))
                    return false;
                for (int y = 0; y < kHeight; ++y)
                    for (int x = 0; x < kWidth; ++x)
                        if (!expect_pixel(image, label, x, y, expected[(kHeight - 1 - y) * kWidth + x]))
                            return false;
            }
            // A silent link fallback would otherwise pass the pixel comparison.
            if (programs[0] == 0 || programs[1] == 0 || (programs[0] != programs[1]) != fetchUploaded) {
                std::fprintf(stderr, "%s: uploaded program selection did not match the property (see GT3 logcat)\n",
                             label);
                return false;
            }
        }
        return true;
    }();
    glDeleteTextures(1, &id);
    if (ok)
        std::printf("PASS: %s (min/mag, region repeat, DATE, As and Ad)\n", name);
    return ok;
}

bool test_resident_fetch(GlesSprites &sprites)
{
    constexpr char name[] = "resident coherent fetch";
    constexpr char extension[] = "GL_EXT_shader_framebuffer_fetch";
    GLint extensionCount = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extensionCount);
    bool coherentFetch = false;
    for (GLint i = 0; i < extensionCount && !coherentFetch; ++i) {
        const auto *entry = reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS, i));
        coherentFetch = entry && std::strcmp(entry, extension) == 0;
    }
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        std::fprintf(stderr, "%s: GL error before fetch draw (0x%04x)\n", name, error);
        return false;
    }
    if (!coherentFetch) {
        std::printf("SKIP: %s (%s not advertised)\n", name, extension);
        return true;
    }
    if (!sprites.framebuffer_fetch()) {
        std::fprintf(stderr, "%s: advertised coherent fetch failed to initialize (see GT3 logcat)\n", name);
        return false;
    }
    const bool depth = test_resident_fetch_depth(sprites);
    const bool uploaded = test_resident_fetch_uploaded(sprites);
    return depth && uploaded;
}
} // namespace

int main()
{
    EglPbuffer egl;
    if (!egl.open())
        return 1;
    std::printf("GLES renderer: %s\n", reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    const auto executor = std::make_unique<GlesSpriteExecutor>();
    // One executor per context; distinct GS pages give each case a fresh clear.
    const bool retail = test_smoke(*executor, 0, "RaceSmoke GIF strips (retail Q=1, untouched gap)", false);
    const bool perspective = test_smoke(*executor, 2, "RaceSmoke GIF strips (point-sampled varying Q)", true);
    const bool workingSet = test_working_set(*executor);
    const bool aliases = test_snapshot_aliases(*executor);
    const bool palette = test_indexed_palette_reload(*executor);
    const bool blend = test_integer_blend(*executor);
    const bool destination = test_destination_alpha_mask(*executor);
    const bool alphaDepth = test_alpha_to_depth(*executor);
    // Share one renderer so its lazy GL programs live across the resident cases.
    GlesSprites sprites;
    if (!sprites.init()) {
        std::fprintf(stderr, "resident model tests: GLES setup failed (see GT3 logcat)\n");
        return 1;
    }
    const bool geometry = test_resident_geometry(sprites);
    const bool fetch = test_resident_fetch(sprites);
    return retail && perspective && workingSet && aliases && palette && blend && destination &&
           alphaDepth && geometry && fetch ? 0 : 1;
}
