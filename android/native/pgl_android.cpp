#include "pgl_android.h"

#include "egl_context.h"
#include "gles_sprite_executor.h"
#include "engine/pgl/G001_flare.h"
#include "platform/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

namespace {
using namespace pglr;

struct Render {
    Gt3EglContext egl;
    GlesSpriteExecutor executor;
    bool opened = false;
};
struct Display {
    uint32_t block = 0, psm = 0;
    int x = 0, y = 0, width = 0, height = 0;
};

std::mutex windowMutex;
std::mutex executorMutex;
ANativeWindow *pendingWindow;
bool windowChanged;
std::unique_ptr<Render> render;
CmdList frame, ready;
GlesSpriteExecutor::Sublists sublists;
CmdList *recording = &frame;
std::vector<uint32_t> retired;
Display display;
float menuAspect, pictureAspect, readyAspect, displayedAspect;
bool enabled = true;
bool readyValid, submitted, initialized;

template <class T> void add(CmdType type, const T &data)
{
    new (recording->add(type, sizeof(T))) T(data);
}

// Called with executorMutex held. This consumes the CPU source without
// making EGL current or depending on a surface.
void upload_now(const CmdUpload &cmd)
{
    if (!render || !render->executor.upload(cmd))
        pclog::write("GLES: invalid immediate GS upload to block 0x%x", cmd.dbp);
}

void release_window(ANativeWindow *window)
{
    if (window)
        ANativeWindow_release(window);
}

bool render_current()
{
    if (!render)
        return false;
    if (!render->opened) {
        if (!render->egl.open())
            return false;
        render->opened = true;
    }
    if (!render->egl.current())
        return false;
    ANativeWindow *window;
    {
        std::lock_guard<std::mutex> lock(windowMutex);
        if (!windowChanged)
            return true;
        windowChanged = false;
        window = pendingWindow;
        pendingWindow = nullptr;
    }
    const bool ok = window ? render->egl.attach(*window) : render->egl.detach();
    release_window(window);
    return ok;
}

void present()
{
    if (!render || !render->egl.current() || !render_current())
        return;
    EGLint width, height;
    if (!render->egl.surface_size(width, height) || (enabled && !submitted))
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (enabled) {
        const double aspect = displayedAspect > 0.0f ? displayedAspect : 4.0 / 3.0;
        const int w = std::max(1, static_cast<int>(std::min<double>(width, height * aspect)));
        const int h = std::max(1, static_cast<int>(std::min<double>(height, width / aspect)));
        const int x = (width - w) / 2, y = (height - h) / 2;
        if (!render->executor.blit_display(display.block, display.psm, display.x, display.y, display.width,
                                           display.height, {x, y, x + w, y + h})) {
            pclog::write("GLES: cannot present GS target 0x%x", display.block);
            submitted = false;
            return;
        }
    }
    if (!render->egl.swap())
        submitted = false;
}
}

namespace pgl_android {

void set_window(ANativeWindow *window)
{
    if (window)
        ANativeWindow_acquire(window);
    std::lock_guard<std::mutex> lock(windowMutex);
    release_window(pendingWindow);
    pendingWindow = window;
    windowChanged = true;
}

bool frame_ok()
{
    return submitted;
}

void shutdown()
{
    render.reset(); // executor's GLES objects die before its EGL context
    {
        std::lock_guard<std::mutex> lock(windowMutex);
        release_window(pendingWindow);
        pendingWindow = nullptr;
        windowChanged = false;
    }
    frame.clear();
    ready.clear();
    sublists.clear();
    retired.clear();
    recording = &frame;
    initialized = readyValid = submitted = false;
    enabled = true;
    menuAspect = pictureAspect = readyAspect = displayedAspect = 0;
    display = {};
}

} // namespace pgl_android

void pglr_init()
{
    // gfx_init runs on the game thread; EGL is made current by the first
    // kick on the render thread, not on that game's bootstrap thread.
    if (!render)
        render = std::make_unique<Render>();
    initialized = true;
}

uint64_t pglr_load64(const volatile unsigned long long *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
void pglr_store64(volatile unsigned long long *p, uint64_t value) { __atomic_store_n(p, value, __ATOMIC_RELAXED); }
void pglr_add64(volatile unsigned long long *p, uint64_t value) { __atomic_fetch_add(p, value, __ATOMIC_RELAXED); }

uint64_t pglr_cycles()
{
    return std::chrono::steady_clock::now().time_since_epoch().count();
}

void pglr_begin_frame()
{
    frame.clear();
    recording = &frame;
    pictureAspect = 0;
}

void pglr_end_frame()
{
    recording = &frame;
    for (const uint32_t block : retired)
        add(CMD_TARGET, CmdTarget{block, 0, 0, -1, -1, 0, 0});
    retired.clear();
    std::swap(frame, ready);
    frame.clear();
    readyAspect = pictureAspect > 0.0f ? pictureAspect : menuAspect;
    readyValid = true;
}

void pglr_kick()
{
    if (!readyValid)
        return;
    readyValid = false;
    const std::lock_guard<std::mutex> lock(executorMutex);
    submitted = initialized && render_current() && render->executor.submit(ready, &sublists);
    if (submitted)
        displayedAspect = readyAspect;
}

void pglr_sync()
{
    // Kicks execute synchronously on the render thread.
    if (render && render->egl.current())
        glFinish();
}

void pglr_set_picture_aspect(float aspect) { pictureAspect = std::isfinite(aspect) ? aspect : 0; }
void pglr_set_menu_aspect(float aspect) { menuAspect = std::isfinite(aspect) ? aspect : 0; }

void pglr_display(uint32_t block, uint32_t psm, uint32_t, int x, int y, int w, int h)
{
    display = {block, psm, x, y, w, h};
    present();
}

void pglr_display_enable(int on)
{
    enabled = on != 0;
    present();
}

void pglr_present_again() { present(); }

void pglr_regs(uint64_t mask, const unsigned long long *reg, const unsigned long long *gen)
{
    auto *c = new (recording->add(CMD_REGS, sizeof(CmdRegs))) CmdRegs;
    c->mask = mask;
    std::memcpy(c->reg, reg, sizeof(c->reg));
    std::memcpy(c->gen, gen, sizeof(c->gen));
    c->key = 0; // Android executes the commands directly, without resolved-run keys
}

void pglr_ad(uint32_t address, uint64_t value) { add(CMD_AD, CmdAd{address, 0, value}); }
void pglr_target(uint32_t block, uint32_t fbw, uint32_t psm, int w, int h)
{
    add(CMD_TARGET, CmdTarget{block, fbw, psm, w, h, 0, 0});
}
void pglr_target_detail(uint32_t block, int w, int h, float dx, float dy)
{
    add(CMD_TARGET, CmdTarget{block, 0, 0, w, h, dx > 0.0f ? dx : 1.0f, dy > 0.0f ? dy : 1.0f});
}

void pglr_buffer_freed(uint32_t block)
{
    if (std::find(retired.begin(), retired.end(), block) == retired.end())
        retired.push_back(block);
}
void pglr_buffer_alloc(uint32_t block)
{
    const auto it = std::find(retired.begin(), retired.end(), block);
    if (it != retired.end()) {
        *it = retired.back();
        retired.pop_back();
    }
}

void pglr_prim(uint32_t prim, const pgl::prim::GsVertex *vertices, int count, uint32_t flags)
{
    if (count <= 0)
        return;
    auto *c = new (recording->add(CMD_PRIM, sizeof(CmdPrim) + sizeof(*vertices) * count)) CmdPrim{prim, flags, count};
    std::memcpy(c + 1, vertices, sizeof(*vertices) * count);
}
void pglr_gif(const void *data, uint32_t qwc, uint32_t flags) { add(CMD_GIF, CmdGif{data, qwc, flags}); }

void pglr_strip(const PglrVu1 *vu, uint32_t prim, const float *xyz, const float *st, const uint32_t *rgba,
                uint32_t constRgba, int n, const uint8_t *lengths, int nStrips, uint32_t flags)
{
    if (!vu || !xyz || n < 3)
        return;
    auto *strip = new (recording->add(CMD_STRIP, sizeof(CmdStrip))) CmdStrip;
    strip->vu = *vu;
    strip->prim = prim;
    strip->xyz = xyz;
    strip->st = st;
    strip->rgba = rgba;
    strip->constRgba = constRgba;
    strip->n = n;
    strip->flags = flags;
    strip->nStrips = lengths ? std::clamp(nStrips, 0, 64) : 0;
    if (strip->nStrips)
        std::memcpy(strip->lengths, lengths, strip->nStrips);
}

void pglr_tri16(const PglrVu1 *vu, uint32_t prim, const int16_t *xyzw, const int16_t *st,
                const uint32_t *rgba, int nTris, uint32_t flags)
{
    if (vu && xyzw && nTris > 0)
        add(CMD_TRI16, CmdTri16{*vu, prim, xyzw, st, rgba, nTris, flags});
}

void pglr_upload(uint32_t dbp, uint32_t dbw, uint32_t dpsm, int dx, int dy, int w, int h,
                 const void *data, int immediate)
{
    const CmdUpload cmd{dbp, dbw, dpsm, dx, dy, w, h, data};
    if (!immediate) {
        add(CMD_UPLOAD, cmd);
        return;
    }
    // The source can be stack storage. Consume it before the caller
    // returns, even if the game has not submitted a frame or opened EGL.
    const std::lock_guard<std::mutex> lock(executorMutex);
    upload_now(cmd);
}

void pglr_tex1_upload(const void *tex1Image, int immediate)
{
    if (!tex1Image)
        return;
    const auto &image = *static_cast<const Tex1Image *>(tex1Image);
    // tex1_set_vram_base already applied the base to each DBP. Copy the
    // register fields now: the game can relink this atlas before the kick.
    const auto transfers = [&](auto submit) {
        for (unsigned i = 0; i < image.nXfer; ++i) {
            const auto &x = image.xfer[i];
            submit(CmdUpload{x.dbp & 0x3fffu, x.dbw, x.dpsm, 0, 0, x.w, x.h, x.data});
        }
    };
    if (immediate) {
        const std::lock_guard<std::mutex> lock(executorMutex);
        transfers(upload_now);
    } else {
        transfers([](const CmdUpload &cmd) { add(CMD_UPLOAD, cmd); });
    }
}

void pglr_sub_begin(const void *header)
{
    recording = &sublists[header];
    recording->clear();
}
void pglr_sub_end() { recording = &frame; }
void pglr_sub_call(const void *header) { add(CMD_SUBCALL, CmdSubcall{header}); }
