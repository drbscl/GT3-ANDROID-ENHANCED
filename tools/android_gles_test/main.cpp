#include "gles_sprite_executor.h"

#include "engine/pgl/native/pgl_state_prim.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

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

bool present_packet(GlesSpriteExecutor &executor, uint32_t framePage,
                    const GifPacket &packet, Image &pixels, const char *name)
{
    const uint32_t frameBlock = framePage * gstex::GS_PAGE_BLOCKS;
    pglr::CmdList list;
    append(list, pglr::CMD_TARGET, pglr::CmdTarget{frameBlock, 1, kPsm, kWidth, kHeight, 0, 0});
    append(list, pglr::CMD_UPLOAD, pglr::CmdUpload{kTextureBlock, 1, kPsm, 0, 0, 4, 2, kTexture.data()});
    const auto ad = [&](unsigned reg, uint64_t value) {
        append(list, pglr::CMD_AD, pglr::CmdAd{reg, 0, value});
    };
    ad(0x4c, framePage | (1ull << 16));                            // FRAME: FBW=1, PSMCT32
    ad(0x40, (uint64_t(kWidth - 1) << 16) | (uint64_t(kHeight - 1) << 48)); // SCISSOR
    ad(0x06, kTextureBlock | (1ull << 14) | (2ull << 26) | (1ull << 30) | (1ull << 34)); // TEX0: 4x2 RGBA, MODULATE
    ad(0x14, 0);                                                   // TEX1: point, no mipmaps
    ad(0x08, 5);                                                   // CLAMP: clamp S and T
    ad(0x46, 1);                                                   // COLCLAMP: on
    ad(0x1a, 1);                                                   // PRMODECONT: attributes from PRIM
    append(list, pglr::CMD_GIF, pglr::CmdGif{&packet, sizeof(packet) / 16, 0});

    // The executor uses a 640x448 reference picture; this keeps the fixture at 1:1 GS pixels.
    if (!executor.submit(list, nullptr, 640, 448, 100)) {
        std::fprintf(stderr, "%s: GLES submit rejected (see GT3 logcat)\n", name);
        return false;
    }
    GlesRenderTarget::Rect source;
    if (!executor.blit_display(frameBlock, kPsm, 0, 0, kWidth, kHeight, {0, 0, kWidth, kHeight}, source)) {
        std::fprintf(stderr, "%s: display blit failed (see GT3 logcat)\n", name);
        return false;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        std::fprintf(stderr, "%s: display readback failed (GL 0x%04x)\n", name, error);
        return false;
    }
    return true;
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
    constexpr uint64_t prim = 4 | pgl::prim::PRIM_TME; // triangle strip, ST rather than UV
    const GifPacket packet{{(1ull << 60) | 0x8001, 0x0e, prim, 0x00}, // PACKED A+D: PRIM
                           smoke_quad(4, 3, 24, 17, 1), smoke_quad(38, 11, 58, 27, varyingQ ? 4 : 1)};
    Image image;
    if (!present_packet(executor, framePage, packet, image, name))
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
    return retail && perspective ? 0 : 1;
}
