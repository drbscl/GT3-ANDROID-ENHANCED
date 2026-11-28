#include "egl_context.h"

#include "platform/log.h"

#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <algorithm>

Gt3EglContext::~Gt3EglContext()
{
    close();
}

bool Gt3EglContext::failed(const char *action)
{
    pclog::write("EGL: %s failed (0x%04X)", action, eglGetError());
    return false;
}

bool Gt3EglContext::open()
{
    if (context_ != EGL_NO_CONTEXT)
        return true;
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr))
        return failed("initialize display");
    display_ = display;

    const EGLint configAttribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    const EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    const EGLint idleAttribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    EGLint count = 0;
    if (eglBindAPI(EGL_OPENGL_ES_API) && eglChooseConfig(display_, configAttribs, &config_, 1, &count) && count > 0 &&
        eglGetConfigAttrib(display_, config_, EGL_MIN_SWAP_INTERVAL, &minSwapInterval_) &&
        eglGetConfigAttrib(display_, config_, EGL_MAX_SWAP_INTERVAL, &maxSwapInterval_)) {
        context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, contextAttribs);
        if (context_ != EGL_NO_CONTEXT) {
            offscreen_ = eglCreatePbufferSurface(display_, config_, idleAttribs);
            if (offscreen_ != EGL_NO_SURFACE && eglMakeCurrent(display_, offscreen_, offscreen_, context_)) {
                pclog::write("EGL: %s (%s)", eglQueryString(display_, EGL_VENDOR),
                             eglQueryString(display_, EGL_VERSION));
                pclog::write("GLES: %s | %s | %s",
                             reinterpret_cast<const char *>(glGetString(GL_VENDOR)),
                             reinterpret_cast<const char *>(glGetString(GL_RENDERER)),
                             reinterpret_cast<const char *>(glGetString(GL_VERSION)));
                return true;
            }
        }
    }
    failed("open OpenGL ES 3 context");
    close();
    return false;
}

bool Gt3EglContext::attach(ANativeWindow &window)
{
    if (context_ == EGL_NO_CONTEXT)
        return false;
    if (&window == window_)
        return true;
    EGLint format = 0;
    if (!eglGetConfigAttrib(display_, config_, EGL_NATIVE_VISUAL_ID, &format))
        return failed("get window visual");
    if (ANativeWindow_setBuffersGeometry(&window, 0, 0, format) != 0) {
        pclog::write("EGL: could not set the native window buffer format");
        return false;
    }
    EGLSurface next = eglCreateWindowSurface(display_, config_, &window, nullptr);
    if (next == EGL_NO_SURFACE)
        return failed("create window surface");
    if (!eglMakeCurrent(display_, next, next, context_)) {
        failed("make window current");
        eglDestroySurface(display_, next);
        return false;
    }
    ANativeWindow_acquire(&window);
    if (surface_ != EGL_NO_SURFACE) {
        eglDestroySurface(display_, surface_);
        ANativeWindow_release(window_);
    }
    surface_ = next;
    window_ = &window;
    return true;
}

bool Gt3EglContext::detach()
{
    if (surface_ == EGL_NO_SURFACE)
        return true;
    if (!eglMakeCurrent(display_, offscreen_, offscreen_, context_))
        return failed("detach window");
    eglDestroySurface(display_, surface_);
    ANativeWindow_release(window_);
    surface_ = EGL_NO_SURFACE;
    window_ = nullptr;
    return true;
}

bool Gt3EglContext::swap()
{
    return surface_ != EGL_NO_SURFACE && (eglSwapBuffers(display_, surface_) || failed("swap window buffers"));
}

bool Gt3EglContext::set_swap_interval(int frames)
{
    if (surface_ == EGL_NO_SURFACE)
        return false;
    const EGLint interval = std::clamp<EGLint>(frames, minSwapInterval_, maxSwapInterval_);
    if (!eglSwapInterval(display_, interval))
        return failed("set swap interval");
    pclog::write("EGL: swap interval requested %d, applied %d (config range %d..%d)",
                 frames, interval, minSwapInterval_, maxSwapInterval_);
    return true;
}

bool Gt3EglContext::surface_size(EGLint &width, EGLint &height) const
{
    return surface_ != EGL_NO_SURFACE &&
           eglQuerySurface(display_, surface_, EGL_WIDTH, &width) &&
           eglQuerySurface(display_, surface_, EGL_HEIGHT, &height) && width > 0 && height > 0;
}

void Gt3EglContext::close()
{
    if (display_ == EGL_NO_DISPLAY)
        return;
    if (eglGetCurrentContext() == context_ && context_ != EGL_NO_CONTEXT)
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (surface_ != EGL_NO_SURFACE) {
        eglDestroySurface(display_, surface_);
        ANativeWindow_release(window_);
    }
    if (offscreen_ != EGL_NO_SURFACE)
        eglDestroySurface(display_, offscreen_);
    if (context_ != EGL_NO_CONTEXT)
        eglDestroyContext(display_, context_);
    eglTerminate(display_);
    display_ = EGL_NO_DISPLAY;
    config_ = nullptr;
    surface_ = offscreen_ = EGL_NO_SURFACE;
    context_ = EGL_NO_CONTEXT;
    window_ = nullptr;
}
