#pragma once

#include <EGL/egl.h>
#include <android/native_window.h>

// Owned and called exclusively by the render thread. A detached context
// remains current so GPU objects survive Android surface replacement.
class Gt3EglContext {
public:
    Gt3EglContext() = default;
    ~Gt3EglContext();
    Gt3EglContext(const Gt3EglContext &) = delete;
    Gt3EglContext &operator=(const Gt3EglContext &) = delete;

    bool open();
    bool attach(ANativeWindow &window);
    bool detach();
    bool swap();
    bool set_swap_interval(int frames);
    bool surface_size(EGLint &width, EGLint &height) const;
    bool current() const { return context_ != EGL_NO_CONTEXT && eglGetCurrentContext() == context_; }

private:
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLConfig config_ = nullptr;
    EGLint minSwapInterval_ = 0, maxSwapInterval_ = 1;
    EGLContext context_ = EGL_NO_CONTEXT;
    EGLSurface offscreen_ = EGL_NO_SURFACE;
    EGLSurface surface_ = EGL_NO_SURFACE;
    ANativeWindow *window_ = nullptr;

    void close();
    bool failed(const char *action);
};
