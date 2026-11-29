#include "pgl_android.h"

#include "platform_overlay_text.h"
#include "egl_context.h"
#include "gles_sprite_executor.h"
#include "engine/pgl/G001_flare.h"
#include "platform/frame_monitor.h"
#include "platform/log.h"
#include "platform/frame_pacing.h"
#include "platform/scheduler.h"
#include "platform/settings.h"

#include <GLES2/gl2ext.h>
#include <android/trace.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

namespace {
using namespace pglr;

struct Output {
    int width, height;
};
struct Display {
    uint32_t block = 0, psm = 0;
    int x = 0, y = 0, width = 0, height = 0;
};
struct Presented {
    GlesRenderTarget::Rect source;
    Output picture, surface;
    int scale;
    bool race;
};

// ATrace marks CPU submission; elapsed queries separately time GLES submit work.
struct SubmitTrace {
    bool begin(double now)
    {
        if (queryOpen)
            return false;
        if (!ATrace_isEnabled()) {
            if (capturing) {
                discard();
                capturing = false;
            }
            return false;
        }
        capturing = true;
        if (!checked) {
            checked = true;
            GLint count = 0;
            glGetIntegerv(GL_NUM_EXTENSIONS, &count);
            for (GLint i = 0; i < count; ++i) {
                const auto *extension = reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS, i));
                if (extension && std::strcmp(extension, "GL_EXT_disjoint_timer_query") == 0) {
                    init_queries();
                    break;
                }
            }
            pclog::write("GLES trace: GPU submit timer %s", available ? "enabled" : "unavailable");
        }
        if (available)
            collect(now);
        ATrace_beginSection("PGL Submit");
        if (available && pending < std::size(queries)) {
            const unsigned slot = (read + pending++) % std::size(queries);
            valid[slot] = true;
            beginQuery(GL_TIME_ELAPSED_EXT, queries[slot]);
            queryOpen = true;
        }
        return true;
    }

    void end(bool sampleValid)
    {
        if (queryOpen) {
            endQuery(GL_TIME_ELAPSED_EXT);
            if (!sampleValid)
                valid[(read + pending - 1) % std::size(queries)] = false;
            queryOpen = false;
        }
        ATrace_endSection();
    }

private:
    static constexpr unsigned capacity = 16;
    bool available = false, checked = false, capturing = false, queryOpen = false;
    GLuint queries[capacity]{};
    bool valid[capacity]{};
    unsigned read = 0, pending = 0;
    PFNGLBEGINQUERYEXTPROC beginQuery = nullptr;
    PFNGLENDQUERYEXTPROC endQuery = nullptr;
    PFNGLGETQUERYOBJECTUIVEXTPROC queryAvailable = nullptr;
    PFNGLGETQUERYOBJECTUI64VEXTPROC result = nullptr;
    double batchStart = 0, totalMs = 0, maxMs = 0;
    unsigned samples = 0;

    void init_queries()
    {
        const auto bitsFor = reinterpret_cast<PFNGLGETQUERYIVEXTPROC>(eglGetProcAddress("glGetQueryivEXT"));
        const auto generate = reinterpret_cast<PFNGLGENQUERIESEXTPROC>(eglGetProcAddress("glGenQueriesEXT"));
        beginQuery = reinterpret_cast<PFNGLBEGINQUERYEXTPROC>(eglGetProcAddress("glBeginQueryEXT"));
        endQuery = reinterpret_cast<PFNGLENDQUERYEXTPROC>(eglGetProcAddress("glEndQueryEXT"));
        queryAvailable = reinterpret_cast<PFNGLGETQUERYOBJECTUIVEXTPROC>(eglGetProcAddress("glGetQueryObjectuivEXT"));
        result = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
        if (!bitsFor || !generate || !beginQuery || !endQuery || !queryAvailable || !result)
            return;
        GLint bits = 0;
        bitsFor(GL_TIME_ELAPSED_EXT, GL_QUERY_COUNTER_BITS_EXT, &bits);
        if (bits > 0) {
            generate(std::size(queries), queries);
            available = std::all_of(std::begin(queries), std::end(queries), [](GLuint query) { return query != 0; });
        }
    }

    void discard()
    {
        // Even discarded slots stay in flight until the driver marks them ready.
        for (unsigned i = 0; i < pending; ++i)
            valid[(read + i) % std::size(queries)] = false;
        batchStart = totalMs = maxMs = 0;
        samples = 0;
    }

    void collect(double now)
    {
        while (pending) {
            GLuint ready = GL_FALSE;
            queryAvailable(queries[read], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (!ready)
                break;
            if (valid[read]) {
                GLuint64 ns = 0;
                result(queries[read], GL_QUERY_RESULT, &ns);
                if (ns) {
                    const double ms = double(ns) * 1e-6;
                    totalMs += ms;
                    maxMs = std::max(maxMs, ms);
                    ++samples;
                }
            }
            read = (read + 1) % std::size(queries);
            --pending;
        }
        // Check after reading results but before publishing any samples.
        GLint disjoint = GL_FALSE;
        glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
        if (disjoint) {
            discard();
            return;
        }
        if (!batchStart)
            batchStart = now;
        if (now - batchStart < 1.0)
            return;
        if (samples)
            pclog::write("GLES trace: GPU submit %.4g ms mean, %.4g ms max (%u samples)",
                         totalMs / samples, maxMs, samples);
        totalMs = maxMs = 0;
        samples = 0;
        batchStart = now;
    }
};

struct Render {
    Gt3EglContext egl;
    GlesSpriteExecutor executor;
    SubmitTrace submitTrace;
    bool opened = false;
    int swapInterval = -1;
    Presented presented{};
};

std::mutex windowMutex;
std::mutex executorMutex;
ANativeWindow *pendingWindow;
bool windowChanged;
std::unique_ptr<Render> render;
Output output;
std::atomic<float> refreshRate{60.0f};
std::atomic<bool> syncToDisplay{false};
std::atomic<double> lastPresent, presentWait;
double recordBegin;
bool recordTracing;
CmdList frame, ready;
CmdList immediateTex1;
GlesSpriteExecutor::Sublists sublists;
CmdList *recording = &frame;
std::vector<uint32_t> retired;
Display display;
float menuAspect, pictureAspect, readyAspect, displayedAspect;
int displayedScale = 100;
bool readyRace, displayedRace;
bool enabled = true;
bool readyValid, submitted, initialized;
bool nextFlareReadback;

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

GlesSpriteExecutor::TexSource &snapshot_tex1(CmdList &list, CmdType type, const Tex1Image *image,
                                           uint32_t base, uint64_t tex0, bool track)
{
    using Source = GlesSpriteExecutor::TexSource;
    using Palette = android_textures::PaletteBlocks;
    const unsigned count = image ? image->nXfer : 0;
    const bool masked = image && track;
    auto *source = new (list.add(type, sizeof(Source) + count * sizeof(CmdUpload) + (masked ? sizeof(Palette) : 0)))
        Source{tex0, reinterpret_cast<uintptr_t>(image), base, image ? image->vramSize : 0u, count, masked};
    auto *uploads = reinterpret_cast<CmdUpload *>(source + 1);
    for (unsigned i = 0; i < count; ++i) {
        const auto &x = image->xfer[i];
        new (uploads + i) CmdUpload{x.dbp & 0x3fffu, x.dbw, x.dpsm, 0, 0, x.w, x.h, x.data};
    }
    if (masked) {
        auto &palette = *new (uploads + count) Palette;
        for (unsigned i = 0; i < image->nTex; ++i) {
            const auto t = gstex::Tex0::decode(image->tex[i].tex0);
            palette.add(t.psm, t.cpsm, t.cbp, t.csa);
        }
        if (const uintptr_t *table = image->ptrTable) {
            const uintptr_t variations = *table++;
            for (uintptr_t v = 0; v < variations; ++v) {
                const auto *records = reinterpret_cast<const uint32_t *>(table[v]);
                if (!records) continue;
                unsigned n = *records++ & 0xffffu;
                while (n--) {
                    const uint32_t e = *records++;
                    const unsigned i = e >> 23;
                    if (i < image->nTex) {
                        const auto t = gstex::Tex0::decode(image->tex[i].tex0);
                        palette.add(t.psm, (e >> 19) & 15, image->vramBase + ((e >> 5) & 0x3fffu), e & 31);
                    }
                }
            }
        }
    }
    return *source;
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
    frame_monitor::reset_samples();
    const bool ok = window ? render->egl.attach(*window) : render->egl.detach();
    if (ok)
        render->swapInterval = -1;
    release_window(window);
    return ok;
}

Output surface_output()
{
    EGLint width, height;
    if (!render->egl.surface_size(width, height))
        return {};
    const std::lock_guard<std::mutex> lock(windowMutex);
    if (!windowChanged)
        output = {width, height};
    return {width, height};
}

Output picture_size(Output surface, float aspect)
{
    if (surface.width <= 0 || surface.height <= 0)
        return {};
    const double a = aspect > 0.0f ? aspect : 4.0 / 3.0;
    return {std::max(1, int(std::lround(std::min<double>(surface.width, surface.height * a)))),
            std::max(1, int(std::lround(std::min<double>(surface.height, surface.width / a))))};
}

void record_present(const Presented &presented)
{
    const auto &old = render->presented;
    const auto &s = presented.source;
    if (s.left == old.source.left && s.bottom == old.source.bottom &&
        s.right == old.source.right && s.top == old.source.top &&
        presented.picture.width == old.picture.width && presented.picture.height == old.picture.height &&
        presented.surface.width == old.surface.width && presented.surface.height == old.surface.height &&
        presented.scale == old.scale && presented.race == old.race)
        return;
    render->presented = presented;
    pclog::write("GLES: presented %s internal %dx%d at (%d,%d), picture %dx%d, surface %dx%d (RenderScale %d%%)",
                 presented.race ? "race" : "menu", s.right - s.left, s.top - s.bottom, s.left, s.bottom,
                 presented.picture.width, presented.picture.height, presented.surface.width,
                 presented.surface.height, presented.scale);
}

void present()
{
    if (!render || !render->egl.current() || !render_current())
        return;
    const Output surface = surface_output();
    if (!surface.width)
        return;
    if (enabled && !submitted)
        return;
    const double outputBegin = sched::now_seconds();
    const Output picture = picture_size(surface, displayedAspect);
    const bool tracing = ATrace_isEnabled();
    if (tracing)
        ATrace_beginSection("PGL Display");
    // The display copy writes every pixel unless this view uses bars.
    // Don't clear a full-screen back buffer immediately before overwriting it.
    if (!enabled || picture.width != surface.width || picture.height != surface.height) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    GlesRenderTarget::Rect source{};
    bool outputOk = true;
    if (enabled) {
        const int x = (surface.width - picture.width) / 2, y = (surface.height - picture.height) / 2;
        outputOk = render->executor.blit_display(display.block, display.psm, display.x, display.y, display.width,
                                                 display.height, {x, y, x + picture.width, y + picture.height}, source);
    }
    if (tracing)
        ATrace_endSection();
    if (!outputOk) {
        pclog::write("GLES: cannot present GS target 0x%x", display.block);
        submitted = false;
        return;
    }
    // EGL intervals describe vblanks, not the desktop setting's queue depth.
    const int interval = (settings::vsync() > 0 || syncToDisplay.load(std::memory_order_relaxed)) ? 1 : 0;
    if (interval != render->swapInterval) {
        render->swapInterval = interval;
        render->egl.set_swap_interval(interval);
    }
    struct Swap {
        Gt3EglContext *egl;
        double end = 0;
        bool success = false;
    } swap{&render->egl};
    const double begin = sched::now_seconds();
    sched::run_outside([](void *arg) {
        auto &s = *static_cast<Swap *>(arg);
        s.success = s.egl->swap();
        s.end = sched::now_seconds();
    }, &swap);
    presentWait.store(presentWait.load(std::memory_order_relaxed) + swap.end - begin, std::memory_order_relaxed);
    if (swap.success) {
        if (enabled)
            record_present({source, picture, surface, displayedScale, displayedRace});
        lastPresent.store(swap.end, std::memory_order_relaxed);
        frame_monitor::add(frame_monitor::PART_OUTPUT, (begin - outputBegin) * 1000.0);
        frame_monitor::add(frame_monitor::PART_PRESENT, (swap.end - begin) * 1000.0);
        frame_monitor::presented();
    } else {
        submitted = false;
    }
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
    output = window ? Output{ANativeWindow_getWidth(window), ANativeWindow_getHeight(window)} : Output{};
    windowChanged = true;
}

void set_refresh_rate(float hz)
{
    if (std::isfinite(hz) && hz > 0)
        refreshRate.store(hz, std::memory_order_relaxed);
}

bool frame_ok()
{
    return submitted;
}

void shutdown()
{
    const std::lock_guard<std::mutex> lock(executorMutex);
    render.reset(); // executor's GLES objects die before its EGL context
    {
        std::lock_guard<std::mutex> lock(windowMutex);
        release_window(pendingWindow);
        pendingWindow = nullptr;
        output = {};
        windowChanged = false;
    }
    frame.clear();
    ready.clear();
    sublists.clear();
    retired.clear();
    recording = &frame;
    initialized = readyValid = submitted = false;
    nextFlareReadback = false;
    enabled = true;
    lastPresent.store(0, std::memory_order_relaxed);
    presentWait.store(0, std::memory_order_relaxed);
    menuAspect = pictureAspect = readyAspect = displayedAspect = 0;
    readyRace = displayedRace = false;
    displayedScale = 100;
    display = {};
}

} // namespace pgl_android

namespace pacing {

double refresh_hz() { return refreshRate.load(std::memory_order_relaxed); }
bool high_refresh() { return refresh_hz() > 61; }
void set_vsync(bool on) { syncToDisplay.store(on, std::memory_order_relaxed); }
double last_present_time() { return lastPresent.load(std::memory_order_relaxed); }
double present_wait_total() { return presentWait.load(std::memory_order_relaxed); }

void output_size(int *w, int *h)
{
    std::lock_guard<std::mutex> lock(windowMutex);
    *w = output.width;
    *h = output.height;
}

// Android renders to a single surface. A two-player game splits this canvas.
int screen_count() { return 1; }
void canvas_size(int *w, int *h) { output_size(w, h); }
void canvas_rect(int i, int *x, int *w)
{
    *x = 0;
    int h;
    if (i == 0)
        output_size(w, &h);
    else
        *w = 0;
}
bool span_active() { return false; }
void want_split_screen() {} // The platform exposes no second presentation surface.

} // namespace pacing

void pglr_init()
{
    // gfx_init runs on the game thread; EGL is made current by the first
    // kick on the render thread, not on that game's bootstrap thread.
    const std::lock_guard<std::mutex> lock(executorMutex);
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
    recordBegin = sched::now_seconds();
    recordTracing = ATrace_isEnabled();
    if (recordTracing)
        ATrace_beginSection("PGL Record");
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
    readyRace = pictureAspect > 0.0f;
    readyAspect = readyRace ? pictureAspect : menuAspect;
    readyValid = true;
    frame_monitor::add(frame_monitor::PART_RECORD, (sched::now_seconds() - recordBegin) * 1000.0);
    if (recordTracing)
        ATrace_endSection();
}

void pglr_kick()
{
    if (!readyValid)
        return;
    readyValid = false;
    const double begin = sched::now_seconds();
    const std::lock_guard<std::mutex> lock(executorMutex);
    submitted = false;
    if (initialized && render_current()) {
        const Output picture = picture_size(surface_output(), readyAspect);
        const int scale = settings::render_scale();
        const bool tracing = render->submitTrace.begin(begin);
        submitted = render->executor.submit(ready, &sublists, picture.width, picture.height, scale);
        if (tracing)
            render->submitTrace.end(submitted);
        if (submitted) {
            displayedAspect = readyAspect;
            displayedScale = scale;
            displayedRace = readyRace;
        }
    }
    frame_monitor::add(frame_monitor::PART_EXECUTE, (sched::now_seconds() - begin) * 1000.0);
}

void pglr_sync()
{
    // The render thread consumes the command list at kick. GL orders
    // subsequent draws and uploads in this context; CPU readbacks already
    // wait at glReadPixels. Don't force the GPU idle at each DMA fence.
}

void pglr_set_picture_aspect(float aspect) { pictureAspect = std::isfinite(aspect) ? aspect : 0; }
void pglr_set_picture_multi(int multi)
{
    static std::atomic_flag reported = ATOMIC_FLAG_INIT;
    if (multi && !reported.test_and_set(std::memory_order_relaxed))
        pclog::write("GLES: multi-display presentation requested; Android uses its single active surface");
}
void pglr_set_menu_aspect(float aspect) { menuAspect = std::isfinite(aspect) ? aspect : 0; }

void pglr_set_design_scale(float kx, float ky)
{
    add(CMD_DESIGN, CmdDesign{std::isfinite(kx) && kx > 0.0f ? kx : 1.0f,
                              std::isfinite(ky) && ky > 0.0f ? ky : 1.0f});
}

void pglr_half_blend(int begin, uint32_t block, uint32_t fbw, uint32_t psm, int w, int h)
{
    add(CMD_HALF_BLEND, CmdHalfBlend{begin, block, fbw, psm, w, h});
}

void pglr_display(uint32_t block, uint32_t psm, uint32_t, int x, int y, int w, int h)
{
    display = {block, psm, x, y, w, h};
    // A visible GSBuffer flip selects a new display source, even after a blank buffer.
    enabled = true;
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

void pglr_model_part(const PglrVu1 *vu, const PglrModelPart *part, uint32_t flags)
{
    if (vu && part && part->model)
        add(CMD_MODEL, CmdModel{*vu, *part, flags, 0, 0});
}

void pglr_model_written(const void *model)
{
    const std::lock_guard<std::mutex> lock(executorMutex);
    if (render)
        render->executor.model_written(model);
}

void pglr_model_loaded(const void *model)
{
    const std::lock_guard<std::mutex> lock(executorMutex);
    if (render)
        render->executor.model_loaded(model);
}

void pglr_modelset_loaded(const void *const *packets, int n)
{
    const std::lock_guard<std::mutex> lock(executorMutex);
    if (render)
        render->executor.modelset_loaded(packets, n);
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
    if (android_textures::enabled()) {
        if (immediate) {
            const std::lock_guard<std::mutex> lock(executorMutex);
            immediateTex1.clear();
            const auto &source = snapshot_tex1(immediateTex1, CMD_TEX1_UPLOAD, &image, image.vramBase, 0, true);
            if (!render || !render->executor.upload_tex1(source))
                pclog::write("GLES: invalid immediate Tex1 upload to block 0x%x", image.vramBase);
        } else {
            snapshot_tex1(*recording, CMD_TEX1_UPLOAD, &image, image.vramBase, 0, true);
        }
        return;
    }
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

void pglr_texture_source(const void *tex1Image, uint32_t vramBase, uint64_t tex0)
{
    const auto *image = static_cast<const Tex1Image *>(tex1Image);
    snapshot_tex1(*recording, CMD_TEX_SOURCE, image, vramBase, tex0, android_textures::enabled());
}

void pglr_readback(uint32_t sbp, uint32_t sbw, uint32_t spsm, int sx, int sy, int w, int h,
                   void *dst, PglrReadbackFunc callback, uintptr_t madr, uint32_t arg)
{
    const uint32_t flags = nextFlareReadback ? READBACK_FLARE : 0;
    nextFlareReadback = false;
    add(CMD_READBACK, CmdReadback{sbp, sbw, spsm, sx, sy, w, h, dst, callback, madr, arg, flags});
}

void pglr_readback_flare() { nextFlareReadback = true; }

void pglr_flare_query(const PglrFlareQuery *query)
{
    if (query)
        add(CMD_FLARE_QUERY, *query);
}

void pglr_pfx_color_correction(uint32_t srcBlock, uint32_t dstBlock, uint32_t fbw, int w, int h,
                               const uint8_t *curve, uint32_t colR, uint32_t colG, uint32_t colB)
{
    auto *cmd = new (recording->add(CMD_PFX_COLOR, sizeof(CmdPfxColor))) CmdPfxColor;
    cmd->src = srcBlock;
    cmd->dst = dstBlock;
    cmd->fbw = fbw;
    cmd->w = w;
    cmd->h = h;
    cmd->colR = colR;
    cmd->colG = colG;
    cmd->colB = colB;
    std::memcpy(cmd->curve, curve, sizeof(cmd->curve));
}

void pglr_pfx_split_rgb(uint32_t srcBlock, uint32_t blockR, uint32_t blockG, uint32_t blockB, int w, int h)
{
    add(CMD_PFX_SPLIT, CmdPfxSplit{srcBlock, blockR, blockG, blockB, w, h});
}

void pglr_post_aa(uint32_t block, int w, int h)
{
    if (settings::anti_aliasing() == settings::AntiAliasing::fxaa)
        add(CMD_POST_AA, CmdPostAa{block, w, h});
}

void pglr_gpu_section(int id) { add(CMD_GPU_SECTION, CmdSection{id}); }

void pglr_set_line_width(float px)
{
    add(CMD_LINE_WIDTH, CmdLineWidth{std::isfinite(px) ? std::max(px, 1.0f) : 1.0f});
}

void pglr_sub_begin(const void *header)
{
    recording = &sublists[header];
    recording->clear();
}
void pglr_sub_end() { recording = &frame; }
void pglr_sub_call(const void *header) { add(CMD_SUBCALL, CmdSubcall{header}); }
