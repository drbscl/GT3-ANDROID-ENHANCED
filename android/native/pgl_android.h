#pragma once

#include <android/native_window.h>

namespace pgl_android {

// Retains a window until the render thread consumes it. Passing nullptr
// switches the render thread back to its offscreen EGL surface.
void set_window(ANativeWindow *window);

// The active Android display's refresh rate, supplied by the surface owner.
void set_refresh_rate(float hz);

// Last kicked frame executed successfully. Called on the render thread.
bool frame_ok();

// Releases GPU and command state after the last frame, on the render
// thread that owns the EGL context. Stop posting windows before shutdown.
void shutdown();

} // namespace pgl_android
