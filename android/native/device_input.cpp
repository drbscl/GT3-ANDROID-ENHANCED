#include "device_input.h"

#include "platform/clutch_input.h"
#include "platform/cockpit_osd.h"
#include "platform/debug_camera.h"
#include "platform/input_map.h"
#include "platform/log.h"
#include "platform/ui_text.h"
#include "platform/wheel.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

namespace {

constexpr wheel::State kNeutralWheel{512, 0, 0, {}, 8};
constexpr int kPedalMax = 255;

struct WheelInput {
    wheel::State report = kNeutralWheel;
    int clutch = -1, gate = -1;
    bool connected = false, gateHeld = false;
};

struct Port {
    WheelInput wheel;
    int controllerClutch = -1;
    unsigned heldKeys = 0;
    int keyGate = -1, gameGate = 0;
};

std::mutex inputMutex;
Port ports[2];
std::atomic<bool> gameFfb[2]{true, true};

bool valid_port(int port) { return port >= 0 && port < 2; }

int remove_deadzone(int value, int full, int percent)
{
    if (!percent)
        return value;
    const int scaled = 100 * value - percent * full;
    const int live = 100 - percent;
    return scaled <= 0 ? 0 : (scaled + live / 2) / live;
}

void apply_cockpit_input(int port, wheel::State &state)
{
    if (!cockpit_osd::active())
        return;
    using namespace cockpit_osd;
    constexpr unsigned hats[]{kPadUp, kPadUp | kPadRight, kPadRight, kPadDown | kPadRight,
                             kPadDown, kPadDown | kPadLeft, kPadLeft, kPadUp | kPadLeft, 0};
    constexpr int cross = input_map::WHEEL_CROSS - input_map::WHEEL_CROSS;
    constexpr int circle = input_map::WHEEL_CIRCLE - input_map::WHEEL_CROSS;
    constexpr int triangle = input_map::WHEEL_TRIANGLE - input_map::WHEEL_CROSS;
    const unsigned held = hats[state.hat] | (state.buttons[cross] ? kPadCross : 0) |
                          (state.buttons[circle] ? kPadCircle : 0) | (state.buttons[triangle] ? kPadTriangle : 0);
    if (pad_state(1, port, held)) {
        state.hat = kNeutralWheel.hat;
        state.buttons[cross] = state.buttons[circle] = state.buttons[triangle] = 0;
    }
}

void report_unavailable_ffb(int port)
{
    // Android's input API exposes vibrators, not a directional torque or a
    // centering spring. Do not turn steering commands into unrelated rumble.
    static std::atomic<bool> reported{false};
    if (!reported.load(std::memory_order_relaxed) && wheel::connected(port) &&
        !reported.exchange(true, std::memory_order_relaxed))
        pclog::write("wheel: Android input devices do not expose steering force feedback");
}

} // namespace

namespace android_input {

int wheel_profile(int vendor, int product, bool hasWheelAxis, bool hasXAxis)
{
    if (!hasWheelAxis && !hasXAxis)
        return kNotWheel;
    // Logitech wheels driven through generic HID typically report steering
    // as X instead of WHEEL. Only accept that alternate axis for known IDs.
    if (vendor == 0x046d) {
        switch (product) {
        case 0xc294: // Driving Force
        case 0xc298: // Driving Force Pro
            return kLogitechYRz;
        case 0xc299: // G25
        case 0xc29b: // G27
        case 0xc24f: // G29
            return kLogitechThreePedals;
        case 0xc20e: // WingMan Formula GP
        case 0xc293: // WingMan Formula Force GP / GT Force
        case 0xc295: // MOMO Force
        case 0xc29a: // Driving Force GT
        case 0xca03: // MOMO Racing
            return kLogitechYZ;
        }
    }
    return hasWheelAxis ? kWheelAxis : kNotWheel;
}

void submit_wheel(int port, bool connected, int steering, int gas, int brake,
                  int buttons, int hat, int clutch, int gate, bool gateHeld)
{
    if (!valid_port(port))
        return;
    const std::lock_guard lock(inputMutex);
    auto &p = ports[port];
    auto &in = p.wheel;
    if (!connected) {
        if (in.gate >= 0)
            p.gameGate = std::max(p.keyGate, 0);
        in = {};
        return;
    }
    in.connected = true;
    in.report.x = std::clamp(steering, 0, 1023);
    in.report.gas = std::clamp(gas, 0, kPedalMax);
    in.report.brake = std::clamp(brake, 0, kPedalMax);
    in.report.hat = hat >= 0 && hat < 8 ? hat : kNeutralWheel.hat;
    auto bits = static_cast<unsigned>(buttons);
    for (auto &button : in.report.buttons) {
        button = bits & 1u;
        bits >>= 1;
    }
    in.clutch = std::clamp(clutch, -1, kPedalMax);
    in.gate = gate >= 0 && gate <= input_map::HS_REVERSE ? gate : -1;
    in.gateHeld = in.gate >= 0 && gateHeld;
}

void submit_controller_clutch(int port, int value)
{
    if (!valid_port(port))
        return;
    const std::lock_guard lock(inputMutex);
    ports[port].controllerClutch = std::clamp(value, -1, kPedalMax);
}

void submit_keyboard_gate(int port, int gate, bool down)
{
    if (!valid_port(port) || gate < -1 || gate > input_map::HS_REVERSE)
        return;
    const std::lock_guard lock(inputMutex);
    auto &p = ports[port];
    if (gate < 0) {
        p.heldKeys = 0;
        p.keyGate = -1;
        p.gameGate = p.wheel.gateHeld ? p.wheel.gate : 0;
    } else {
        const unsigned bit = 1u << gate;
        if (down) {
            if (!(p.heldKeys & bit) && !debug_camera::holds_input())
                p.keyGate = gate;
            p.heldKeys |= bit;
        } else {
            p.heldKeys &= ~bit;
        }
    }
}

} // namespace android_input

namespace wheel {

bool read(int port, State *out)
{
    if (!valid_port(port))
        return false;
    {
        const std::lock_guard lock(inputMutex);
        const auto &in = ports[port].wheel;
        if (!in.connected)
            return false;
        if (debug_camera::holds_input()) {
            *out = kNeutralWheel;
            return true;
        }
        *out = in.report;
    }
    const int profile = input_map::kWheel1 + port;
    const int steer = out->x - kNeutralWheel.x;
    const int steerDz = input_map::deadzone(profile, 0);
    out->x = kNeutralWheel.x + (steer < 0 ? -remove_deadzone(-steer, 512, steerDz)
                                         : remove_deadzone(steer, 511, steerDz));
    out->gas = remove_deadzone(out->gas, kPedalMax, input_map::deadzone(profile, 1));
    out->brake = remove_deadzone(out->brake, kPedalMax, input_map::deadzone(profile, 2));
    apply_cockpit_input(port, *out);
    return true;
}

bool connected(int port)
{
    if (!valid_port(port))
        return false;
    const std::lock_guard lock(inputMutex);
    return ports[port].wheel.connected;
}

bool preferred(int port) { return !input_map::plays_with_controller(port) && connected(port); }

void force(int port, float f)
{
    if (f != 0.0f)
        report_unavailable_ffb(port);
}

void spring(int port, bool on, float k, float clip)
{
    if (on && k > 0.0f && clip > 0.0f)
        report_unavailable_ffb(port);
}

void set_game_ffb(int port, bool on)
{
    if (valid_port(port))
        gameFfb[port].store(on, std::memory_order_relaxed);
}

bool game_ffb(int port)
{
    return !valid_port(port) || gameFfb[port].load(std::memory_order_relaxed);
}

} // namespace wheel

namespace clutch_input {

float clutch(int player, bool wheel)
{
    if (!valid_port(player))
        return -1.0f;
    int value;
    {
        const std::lock_guard lock(inputMutex);
        const auto &p = ports[player];
        value = wheel ? p.wheel.clutch : p.controllerClutch;
    }
    if (value < 0)
        return -1.0f;
    if (debug_camera::holds_input())
        return 0.0f;
    if (wheel) {
        const int percent = input_map::deadzone(input_map::kWheel1 + player, input_map::kWheelClutchDeadzone);
        value = remove_deadzone(value, kPedalMax, percent);
    }
    return value / static_cast<float>(kPedalMax);
}

int gate(int player)
{
    if (!valid_port(player))
        return -1;
    const std::lock_guard lock(inputMutex);
    auto &p = ports[player];
    if (p.wheel.gate < 0 && p.keyGate < 0 && !p.heldKeys)
        return -1;
    if (!debug_camera::holds_input()) {
        if (p.wheel.gateHeld) {
            if (p.keyGate >= 0)
                p.keyGate = 0;
            p.gameGate = p.wheel.gate;
        } else {
            if (p.heldKeys && (p.keyGate < 0 || !(p.heldKeys & (1u << p.keyGate)))) {
                // A remaining held key takes precedence over a released key.
                for (int i = input_map::HS_REVERSE; i >= 0; --i) {
                    if (p.heldKeys & (1u << i)) {
                        p.keyGate = i;
                        break;
                    }
                }
            }
            p.gameGate = std::max(p.keyGate, 0);
        }
    }
    return p.gameGate;
}

bool gate_held(int player)
{
    if (!valid_port(player) || debug_camera::holds_input())
        return false;
    const std::lock_guard lock(inputMutex);
    const auto &p = ports[player];
    return p.wheel.gateHeld || p.heldKeys;
}

void clutch_text(int profile, char *out, int n)
{
    if (n <= 0)
        return;
    out[0] = '\0';
    if (profile >= input_map::kController1 && profile <= input_map::kWheel2) {
        const bool wheel = input_map::is_wheel(profile);
        if (clutch(profile - (wheel ? input_map::kWheel1 : input_map::kController1), wheel) >= 0.0f)
            std::snprintf(out, n, "%s", wheel ? tr("Clutch pedal") : tr("Clutch"));
    }
}

} // namespace clutch_input
