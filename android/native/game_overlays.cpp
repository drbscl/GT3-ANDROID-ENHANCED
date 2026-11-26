#include "game_overlays.h"

#include "pad.h"
#include "platform_overlay_text.h"
#include "platform/cockpit_osd.h"
#include "platform/debug_camera.h"
#include "platform/frame_monitor.h"
#include "platform/frame_pacing.h"
#include "platform/settings.h"
#include "platform/settings_menu.h"
#include "platform/song_osd.h"
#include "platform/system_menu.h"
#include "platform/ui_text.h"

#include <android/keycodes.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace {

using Clock = std::chrono::steady_clock;
std::mutex noticeMutex;
char noticeText[1024];
std::chrono::duration<double> noticeDuration;
Clock::time_point noticeStart;

std::string settings_notice()
{
    std::lock_guard<std::mutex> lock(noticeMutex);
    if (!noticeText[0])
        return {};
    const auto now = Clock::now();
    if (noticeStart == Clock::time_point{})
        noticeStart = now;
    if (now - noticeStart >= noticeDuration) {
        noticeText[0] = '\0';
        return {};
    }
    return noticeText;
}

constexpr unsigned Select = 1u << 0, L3 = 1u << 1, R3 = 1u << 2;
constexpr unsigned Up = 1u << 4, Right = 1u << 5, Down = 1u << 6, Left = 1u << 7;
constexpr unsigned L1 = 1u << 10, R1 = 1u << 11, Triangle = 1u << 12, Circle = 1u << 13, Cross = 1u << 14;

// The game thread applies control edges. UI input only updates the held
// keys and queues the toggle edges, so a short press survives between frames.
std::mutex cameraMutex;
bool inRace;
std::atomic<bool> cameraActive{false}, cameraLocked{false};
unsigned keyboardHeld, keyboardPressed, cameraPadHeld;

enum Flight {
    Forward, Backward, StrafeLeft, StrafeRight, Rise, Fall, LookLeft, LookRight, LookUp, LookDown,
    Faster, Slower, Wider, Narrower, Lock, YLook, Ground,
};

int flight_key(int code)
{
    switch (code) {
    case AKEYCODE_W: return Forward;
    case AKEYCODE_S: return Backward;
    case AKEYCODE_A: return StrafeLeft;
    case AKEYCODE_D: return StrafeRight;
    case AKEYCODE_E: return Rise;
    case AKEYCODE_Q: return Fall;
    case AKEYCODE_J: return LookLeft;
    case AKEYCODE_L: return LookRight;
    case AKEYCODE_I: return LookUp;
    case AKEYCODE_K: return LookDown;
    case AKEYCODE_PLUS: case AKEYCODE_EQUALS: case AKEYCODE_NUMPAD_ADD: return Faster;
    case AKEYCODE_MINUS: case AKEYCODE_NUMPAD_SUBTRACT: return Slower;
    case AKEYCODE_PAGE_UP: return Wider;
    case AKEYCODE_PAGE_DOWN: return Narrower;
    case AKEYCODE_F: return Lock;
    case AKEYCODE_Y: return YLook;
    case AKEYCODE_G: return Ground;
    default: return -1;
    }
}

bool toggle_debug_camera()
{
    std::lock_guard<std::mutex> lock(cameraMutex);
    if (!inRace)
        return false;
    const bool active = !cameraActive.load(std::memory_order_relaxed);
    if (active)
        cockpit_osd::stop();
    cameraLocked = false;
    cameraActive = active;
    keyboardHeld = keyboardPressed = cameraPadHeld = 0;
    settings_menu::notice(active ? tr("DEBUG CAMERA ENABLED") : tr("DEBUG CAMERA DISABLED"), 2.0);
    return true;
}

constexpr float stick(uint8_t value)
{
    return (value - 128) / (value < 128 ? 128.0f : 127.0f);
}

} // namespace

namespace settings_menu {

void notice(const char *text, double seconds)
{
    std::lock_guard<std::mutex> lock(noticeMutex);
    snprintf(noticeText, sizeof(noticeText), "%s", text ? text : "");
    noticeDuration = std::chrono::duration<double>(seconds);
    noticeStart = {};
}

} // namespace settings_menu

namespace system_menu {
namespace {
bool newGameRun; // Set by the runner before starting the game thread.
}

void set_new_game_run() { newGameRun = true; }
bool new_game_run() { return newGameRun; }

} // namespace system_menu

namespace debug_camera {

void race(bool on)
{
    std::lock_guard<std::mutex> lock(cameraMutex);
    inRace = on;
    cameraActive = false;
    cameraLocked = false;
    keyboardHeld = keyboardPressed = cameraPadHeld = 0;
    cockpit_osd::stop();
    cockpit_osd::request(cockpit_osd::kRequestNone);
}

void key() { toggle_debug_camera(); }
bool active() { return cameraActive.load(std::memory_order_relaxed); }
bool holds_input() { return active() && !cameraLocked.load(std::memory_order_relaxed); }

void read(Controls *out)
{
    *out = {};
    const gamepad::State pad = android_pad::raw_state(0);
    std::lock_guard<std::mutex> lock(cameraMutex);
    if (!active())
        return;
    const unsigned pressed = pad.buttons & ~cameraPadHeld;
    cameraPadHeld = pad.buttons;
    const unsigned keys = keyboardPressed;
    keyboardPressed = 0;
    const auto edge = [keys, pressed](int key, unsigned button) {
        return (keys & (1u << key)) || (pressed & button);
    };
    if (edge(Lock, R3)) {
        const bool locked = !cameraLocked.load(std::memory_order_relaxed);
        cameraLocked = locked;
        settings_menu::notice(locked ? tr("DEBUG CAMERA LOCKED") : tr("DEBUG CAMERA UNLOCKED"), 2.0);
    }
    if (cameraLocked.load(std::memory_order_relaxed))
        return;
    if (edge(YLook, L3)) {
        const bool enabled = !settings::debug_camera_y_look();
        settings::set_debug_camera_y_look(enabled);
        settings_menu::notice(enabled ? tr("DEBUG CAMERA Y-AXIS LOOK ON") : tr("DEBUG CAMERA Y-AXIS LOOK OFF"), 2.0);
    }
    if (edge(Ground, Triangle)) {
        const bool enabled = !settings::debug_camera_ground();
        settings::set_debug_camera_ground(enabled);
        settings_menu::notice(enabled ? tr("DEBUG CAMERA GROUND COLLISION ON") : tr("DEBUG CAMERA GROUND COLLISION OFF"), 2.0);
    }
    const auto value = [&](int key, unsigned button = 0) -> float {
        return ((keyboardHeld & (1u << key)) || (pad.buttons & button)) ? 1.0f : 0.0f;
    };
    const auto axis = [&](int plus, int minus, float analog) {
        return std::clamp(value(plus) - value(minus) + analog, -1.0f, 1.0f);
    };
    const auto trigger = [&](unsigned index, unsigned button) -> float {
        const uint8_t pressure = pad.pressure[index];
        return pressure ? pressure / 255.0f : (pad.buttons & button) ? 1.0f : 0.0f;
    };
    out->forward = axis(Forward, Backward, -stick(pad.sticks[3]));
    out->right = axis(StrafeRight, StrafeLeft, stick(pad.sticks[2]));
    out->up = axis(Rise, Fall, trigger(11, 1u << 9) - trigger(10, 1u << 8));
    out->lookRight = axis(LookRight, LookLeft, stick(pad.sticks[0]));
    out->lookUp = axis(LookUp, LookDown, -stick(pad.sticks[1]));
    out->faster = value(Faster, R1) - value(Slower, L1);
    out->fov = value(Wider, Up) - value(Narrower, Down);
}

void notice(const char *text, double seconds) { settings_menu::notice(text, seconds); }

} // namespace debug_camera

namespace android_overlays {

bool debug_key(int code, bool down)
{
    const int key = flight_key(code);
    if (key < 0)
        return false;
    std::lock_guard<std::mutex> lock(cameraMutex);
    const unsigned mask = 1u << key;
    const bool wasHeld = (keyboardHeld & mask) != 0;
    const bool capture = debug_camera::active() && (key == Lock || debug_camera::holds_input());
    if (!down) {
        keyboardHeld &= ~mask;
        return wasHeld;
    }
    if (capture) {
        if (!wasHeld && (key == Lock || key == YLook || key == Ground))
            keyboardPressed |= mask;
        keyboardHeld |= mask;
    }
    return capture;
}

bool control(int action)
{
    switch (action) {
    case kSongToggle:
    case kSongPrevious:
    case kSongNext:
        if (!song_osd::controls_available(action != kSongToggle))
            return false;
        if (action == kSongToggle)
            song_osd::toggle();
        else
            song_osd::step(action == kSongNext ? 1 : -1);
        return true;
    case kDebugToggle:
        return toggle_debug_camera();
    case kMonitorCycle:
        frame_monitor::toggle();
        return true;
    }
    std::lock_guard<std::mutex> lock(cameraMutex);
    if (!inRace || debug_camera::active())
        return false;
    switch (action) {
    case kCockpitToggle: cockpit_osd::toggle(); return true;
    case kCustomEdit: cockpit_osd::toggle_custom(cockpit_osd::kRequestEdit); return true;
    case kCustomNewGlobal: cockpit_osd::toggle_custom(cockpit_osd::kRequestNewGlobal); return true;
    case kCustomNewCar: cockpit_osd::toggle_custom(cockpit_osd::kRequestNewCar); return true;
    case kCustomDelete: cockpit_osd::request(cockpit_osd::kRequestDelete); return true;
    }
    if (!cockpit_osd::active())
        return false;
    switch (action) {
    case kAxisPrevious: cockpit_osd::axis_key(-1); return true;
    case kAxisNext: cockpit_osd::axis_key(1); return true;
    case kAdjustLess: cockpit_osd::adjust_key(-1); return true;
    case kAdjustMore: cockpit_osd::adjust_key(1); return true;
    case kSave: cockpit_osd::save_key(); return true;
    case kCancel: cockpit_osd::cancel_key(); return true;
    case kReset: cockpit_osd::reset_key(); return true;
    default: return false;
    }
}

std::array<std::string, kPanelCount> snapshot()
{
    std::array<std::string, kPanelCount> result;
    result[kNotice] = settings_notice();
    if (result[kNotice].empty())
        result[kNotice] = osd::overlay_text();
    result[kSong] = song_osd::overlay_text();
    result[kChallenge] = challenge_osd::overlay_text();
    result[kCamera] = cockpit_osd::overlay_text();
    result[kMonitor] = frame_monitor::overlay_text(pacing::refresh_hz());
    return result;
}

} // namespace android_overlays

namespace android_pad {

void reset_overlay_keys()
{
    std::lock_guard<std::mutex> lock(cameraMutex);
    keyboardHeld = keyboardPressed = cameraPadHeld = 0;
}

void filter_overlays(int port, gamepad::State &state, unsigned pressed)
{
    if (debug_camera::holds_input()) {
        state = {0, {128, 128, 128, 128}, {}};
        return;
    }
    if (cockpit_osd::active()) {
        const unsigned b = state.buttons;
        const unsigned editor = ((b & Up) ? cockpit_osd::kPadUp : 0) | ((b & Down) ? cockpit_osd::kPadDown : 0) |
                                ((b & Left) ? cockpit_osd::kPadLeft : 0) | ((b & Right) ? cockpit_osd::kPadRight : 0) |
                                ((b & Cross) ? cockpit_osd::kPadCross : 0) | ((b & Circle) ? cockpit_osd::kPadCircle : 0) |
                                ((b & Triangle) ? cockpit_osd::kPadTriangle : 0);
        if (cockpit_osd::pad_state(0, port, editor)) {
            state.buttons &= ~(Up | Down | Left | Right | Cross | Circle | Triangle);
            // Don't report pressure for the D-pad and editor face buttons.
            std::fill_n(state.pressure, 7, 0);
        }
        return;
    }
    // Like the desktop hotkeys, song controls do not block game controls.
    if (port == 0) {
        if (pressed & Select)
            song_osd::toggle();
        else if (pressed & Up)
            song_osd::step(-1);
        else if (pressed & Down)
            song_osd::step(1);
    }
}

} // namespace android_pad
