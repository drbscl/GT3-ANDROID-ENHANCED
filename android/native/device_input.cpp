#include "device_input.h"

#include "controller_profiles.h"
#include "pad.h"
#include "wheel_calibration.h"

#include "platform/clutch_input.h"
#include "platform/cockpit_osd.h"
#include "platform/debug_camera.h"
#include "platform/settings.h"
#include "platform/log.h"
#include "platform/ui_text.h"
#include "platform/wheel.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>

namespace {

constexpr wheel::State kNeutralWheel{512, 0, 0, {}, 8};
using namespace input_map;

struct Device {
    std::string name;
    int kind;
    bool g27, alphabeticKeyboard;
    uint32_t padButtons = 0, knownPadButtons = 0;
    unsigned axisMask = 0, axisHat = 0, keyHat = 0, triggerKeys = 0;
    unsigned keyboardPorts = 0, knownTriggerKeys = 0;
    std::bitset<256> keys;
    std::array<uint8_t, 128> buttons{};
    std::array<int16_t, android_input::kAxes> axes{};
    unsigned calibrationProfiles = 0;
    int16_t calibrated[2][android_input::kCalibratedWheelAxes]{};
};

struct Port {
    const Device *pad = nullptr, *wheel = nullptr, *externalPad = nullptr;
    bool keyboardPad = false, padPublished = false;
    bool physical = false;
    int gate = -1, preferredKeyGate = -1;
    bool gateLatched = false, gateHeld = false;
};

std::mutex inputMutex;
std::map<int, Device> devices;
const Device *named[kMaxDevices];
Port ports[2];
std::bitset<256> keyboard;
std::bitset<256> shifterKeys;
std::bitset<256> driveKeys[2];
Profile profiles[kProfileCount];
unsigned namedMasks[kProfileCount];
unsigned automaticGates[2];
android_input::WheelCalibration wheelCalibration[2];
unsigned calibratedAxes[2];
bool ready;
std::atomic<bool> gameFfb[2]{true, true};

bool valid_port(int port) { return port >= 0 && port < 2; }
bool key_down(int vk) { return keyboard[vk]; }
bool shifter_has_keys()
{
    return settings::h_shifter() && settings::shift_behavior() == settings::ShiftBehavior::clutch;
}
bool drive_key_down(int vk) { return keyboard[vk] && !(shifterKeys[vk] && shifter_has_keys()); }

bool equal_name(const std::string &name, const char *match)
{
    return *match && strcasecmp(name.c_str(), match) == 0;
}

const char *wheel_name(int port)
{
    const auto &p = profiles[kWheel1 + port];
    return p.device[0] ? p.device : steer_device(p);
}

void refresh_named()
{
    for (int n = 0; n < kMaxDevices; ++n) {
        named[n] = nullptr;
        const char *name = device_name(n + 1);
        for (const auto &[id, device] : devices) {
            if (equal_name(device.name, name)) {
                named[n] = &device;
                break;
            }
        }
    }
}

void refresh_keyboard()
{
    keyboard.reset();
    for (auto &p : ports)
        p.keyboardPad = false;
    for (const auto &[id, device] : devices) {
        keyboard |= device.keys;
        for (int port = 0; port < 2; ++port)
            ports[port].keyboardPad |= (device.keyboardPorts & (1u << port)) != 0;
    }
}

int16_t signed_axis(float value)
{
    return static_cast<int16_t>(std::lround(value * (value < 0.0f ? 32768.0f : 32767.0f)));
}

void radial(int16_t *xy, int percent)
{
    if (!percent)
        return;
    const float x = xy[0] / 32768.0f, y = xy[1] / 32768.0f;
    const float magnitude = std::sqrt(x * x + y * y);
    const float scaled = magnitude > 0.0f ? apply_deadzone(magnitude, percent / 100.0f) / magnitude : 0.0f;
    xy[0] = signed_axis(x * scaled);
    xy[1] = signed_axis(y * scaled);
}

PadSource pad_source(const Device &device, int profile)
{
    const auto hat = device.axisHat | device.keyHat;
    PadSource pad{device.padButtons | ((hat & 1) << 11) | ((hat & 4) << 10) |
                                    ((hat & 8) << 10) | ((hat & 2) << 13), {}};
    std::copy_n(device.axes.begin(), kPadAxes, pad.axes);
    for (int trigger = 0; trigger < 2; ++trigger) {
        auto &axis = pad.axes[kPadAxisLeftTrigger + trigger];
        axis = device.triggerKeys & (1u << trigger) ? 32767 : std::max<int16_t>(axis, 0);
    }
    if (profile == kController1 || profile == kController2) {
        radial(pad.axes, deadzone(profile, 0));
        radial(pad.axes + 2, deadzone(profile, 1));
        const float d = deadzone(profile, 2) / 100.0f;
        for (int a = kPadAxisLeftTrigger; a <= kPadAxisRightTrigger; ++a)
            pad.axes[a] = signed_axis(apply_deadzone(pad.axes[a] / 32767.0f, d));
    }
    return pad;
}

struct PhysicalSource {
    PadSource pad;
    JoySource joy;
    uint8_t hat;

    DeviceSource snapshot(const Device &device, int profile)
    {
        hat = device.axisHat | device.keyHat;
        joy = {static_cast<int>(device.buttons.size()), android_input::kAxes, 1,
               device.buttons.data(), device.axes.data(), &hat};
        if (device.kind != android_input::kController)
            return {nullptr, &joy};
        pad = pad_source(device, profile);
        return {&pad, &joy};
    }
};

// Stack-backed snapshots; the source pointers remain valid for one mapping pass.
struct Mapping {
    const Device *own;
    int wheelPort;
    PhysicalSource ownSource;
    PhysicalSource physical[kMaxDevices];
    DeviceSource namedSource[kMaxDevices]{};
    Sources sources{nullptr, nullptr, nullptr, 0, namedSource, kMaxDevices};

    Mapping(int profile, const Device *device, bool (*key)(int))
        : own(device), wheelPort(is_wheel(profile) ? profile - kWheel1 : -1)
    {
        sources.key = key;
        if (own) {
            const auto src = ownSource.snapshot(*own, profile);
            sources.pad = src.pad;
            sources.joy = src.joy;
        }
        for (int i = 0; i < kMaxDevices; ++i) {
            if (named[i] && (namedMasks[profile] & (1u << i)))
                namedSource[i] = physical[i].snapshot(*named[i], profile);
        }
    }

    const Device *device(const Binding &binding) const
    {
        return !binding.device ? own : binding.device <= kMaxDevices ? named[binding.device - 1] : nullptr;
    }

    float read(const Binding &binding) const
    {
        if (binding.source == Source::joy_axis) {
            const auto *source = device(binding);
            if (!source || binding.index >= android_input::kAxes || !(source->axisMask & (1u << binding.index)))
                return 0.0f;
            if (wheelPort >= 0 && binding.index < android_input::kCalibratedWheelAxes &&
                (source->calibrationProfiles & (1u << wheelPort)) &&
                (calibratedAxes[wheelPort] & (1u << binding.index))) {
                const JoySource axis{0, 1, 0, nullptr, &source->calibrated[wheelPort][binding.index], nullptr};
                return value({Source::joy_axis, 0, binding.dir, 0}, {nullptr, &axis, nullptr, 0, nullptr, 0});
            }
        }
        return value(binding, sources);
    }

    float control(int profile, int control, const Binding **winner = nullptr) const
    {
        const auto &map = profiles[profile].map[control];
        const float a = read(map[0]), b = read(map[1]);
        if (winner)
            *winner = b > a ? &map[1] : &map[0];
        return std::max(a, b);
    }

    float axis(int profile, int minus, int plus) const
    {
        return control(profile, plus) - control(profile, minus);
    }
};

bool has_pad(const Port &p) { return p.pad || p.externalPad || p.keyboardPad; }

void refresh_pads()
{
    constexpr struct { int bit, pressure; } buttons[] = {
        {4, 2}, {6, 3}, {7, 1}, {5, 0}, {14, 6}, {13, 5}, {15, 7}, {12, 4},
        {10, 8}, {11, 9}, {8, 10}, {9, 11}, {1, -1}, {2, -1}, {0, -1}, {3, -1},
    };
    const auto stick = [](float v) { return static_cast<uint8_t>(std::lround(128.0f + v * (v < 0 ? 128 : 127))); };
    for (int port = 0; port < 2; ++port) {
        auto &p = ports[port];
        const bool pad = has_pad(p), physical = pad || p.wheel;
        if (pad) {
            const int profile = kController1 + port;
            const Mapping map(profile, p.pad, drive_key_down);
            gamepad::State state{};
            for (int c = PAD_UP; c <= PAD_START; ++c) {
                const Binding *b;
                const float v = map.control(profile, c, &b);
                const bool trigger = (b->source == Source::pad_axis && b->index >= kPadAxisLeftTrigger) ||
                                     (b->source == Source::joy_axis && std::abs(b->dir) == 2);
                const bool pressed = v >= (trigger ? 16.0f / 255.0f : 0.5f);
                if (pressed)
                    state.buttons |= 1u << buttons[c].bit;
                if ((pressed || trigger) && buttons[c].pressure >= 0)
                    state.pressure[buttons[c].pressure] = static_cast<uint8_t>(std::lround(v * 255.0f));
            }
            state.sticks[0] = stick(map.axis(profile, PAD_RSTICK_LEFT, PAD_RSTICK_RIGHT));
            state.sticks[1] = stick(map.axis(profile, PAD_RSTICK_UP, PAD_RSTICK_DOWN));
            state.sticks[2] = stick(map.axis(profile, PAD_LSTICK_LEFT, PAD_LSTICK_RIGHT));
            state.sticks[3] = stick(map.axis(profile, PAD_LSTICK_UP, PAD_LSTICK_DOWN));
            android_pad::submit(port, &state, !p.padPublished);
        } else if (p.padPublished || (physical && !p.physical)) {
            android_pad::submit(port, nullptr, true);
        }
        p.padPublished = pad;
        p.physical = physical;
    }
}

int status(bool handled = true)
{
    return (handled ? android_input::kHandled : 0) | (ports[0].physical ? android_input::kPrimary : 0);
}

int wheel_port(const Device &device)
{
    for (int port = 0; port < 2; ++port)
        if (ports[port].wheel == &device)
            return port;
    for (int port = 0; port < 2; ++port)
        if (!ports[port].wheel && equal_name(device.name, wheel_name(port)))
            return port;
    for (int port = 0; port < 2; ++port)
        if (!ports[port].wheel && !*wheel_name(port))
            return port;
    return -1;
}

void assign(const Device &device)
{
    const Device *d = &device;
    int external = -1;
    for (int port = 0; port < 2; ++port) {
        const auto &profile = profiles[kController1 + port];
        for (int c = PAD_UP; c < kPadControlCount; ++c) {
            const int name = profile.map[c][0].device;
            if (c != PAD_CLUTCH && name && name <= kMaxDevices && named[name - 1] == d) {
                ports[port].externalPad = d;
                if (external < 0)
                    external = port;
                break;
            }
        }
    }
    if (device.kind == android_input::kWheel) {
        if (const int port = wheel_port(device); port >= 0)
            ports[port].wheel = d;
        return;
    }
    if (device.kind != android_input::kController || ports[0].pad == d || ports[1].pad == d)
        return;
    if (external >= 0) {
        if (device.knownPadButtons && !ports[external].pad)
            ports[external].pad = d;
        return;
    }
    // Button-number-only HID units bound as pedals or shifters must not
    // grab a controller port when a gear or pedal is engaged.
    if (!device.knownPadButtons &&
        (names_device(profiles[kWheel1], device.name.c_str()) || names_device(profiles[kWheel2], device.name.c_str()) ||
         names_device(profiles[kHShifter1], device.name.c_str()) || names_device(profiles[kHShifter2], device.name.c_str())))
        return;
    for (auto &p : ports) {
        if (!p.pad) {
            p.pad = d;
            return;
        }
    }
}

void refresh_gates()
{
    if (debug_camera::holds_input())
        return;
    for (int port = 0; port < 2; ++port) {
        auto &p = ports[port];
        const int profile = kHShifter1 + port;
        const Mapping map(profile, nullptr, key_down);
        int physical = -1, keys = -1;
        bool available = false;
        for (int c = 0; c < kHShifterControlCount; ++c) {
            const auto &b = profiles[profile].map[c][0];
            const int rawButton = android_input::g27_gate_button(c);
            const bool automatic = (automaticGates[port] & (1u << c)) && p.wheel && p.wheel->g27 && rawButton >= 0;
            available |= automatic || map.device(b) != nullptr;
            if ((automatic && p.wheel->buttons[rawButton]) || (b.source != Source::key && map.read(b) >= 0.5f))
                physical = c;
            if (b.source == Source::key && key_down(b.index) && (keys < 0 || keys != p.preferredKeyGate))
                keys = c;
        }
        p.gateHeld = physical >= 0 || keys >= 0;
        if (physical >= 0) {
            p.gate = physical;
            p.gateLatched = false;
        } else if (keys >= 0) {
            p.gate = keys;
            p.gateLatched = true;
        } else if (!p.gateLatched) {
            p.gate = available ? HS_NEUTRAL : -1;
        }
    }
}

void refresh()
{
    refresh_pads();
    refresh_gates();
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

void load_profiles()
{
    const std::lock_guard lock(inputMutex);
    const char *ini = settings_ini::ini_path().c_str();
    for (int p = 0; p < kProfileCount; ++p) {
        profiles[p] = profile(p);
        const unsigned automatic = apply_android_defaults(ini, p, profiles[p]);
        if (is_wheel(p)) {
            const int port = p - kWheel1;
            wheelCalibration[port] = load_wheel_calibration(ini, p);
            calibratedAxes[port] = wheelCalibration[port].axes();
        }
        for (int c = 0; c < control_count(p); ++c)
            for (const auto &b : profiles[p].map[c])
                if (b.device && b.device <= kMaxDevices)
                    namedMasks[p] |= 1u << (b.device - 1);
        if (is_hshifter(p)) {
            automaticGates[p - kHShifter1] = automatic;
            for (int c = 0; c < kHShifterControlCount; ++c) {
                const auto &b = profiles[p].map[c][0];
                if (b.source == Source::key)
                    shifterKeys.set(b.index);
            }
        }
    }
    for (int port = 0; port < 2; ++port)
        for (int c = PAD_UP; c < kPadControlCount; ++c) {
            if (c == PAD_CLUTCH)
                continue;
            const auto &b = profiles[kController1 + port].map[c][1];
            if (b.source == Source::key)
                driveKeys[port].set(b.index);
        }
    refresh_named();
    ready = true;
}

int add_device(int id, const char *name, const char *descriptor, int kind, bool canSteer, bool g27,
               bool alphabeticKeyboard, unsigned buttons)
{
    const std::lock_guard lock(inputMutex);
    if (!ready)
        return -1;
    auto [it, inserted] = devices.try_emplace(id);
    auto &device = it->second;
    if (inserted) {
        device.name = name;
        device.kind = canSteer && (equal_name(device.name, wheel_name(0)) || equal_name(device.name, wheel_name(1)))
                          ? kWheel : kind;
        device.g27 = g27;
        device.alphabeticKeyboard = alphabeticKeyboard;
        device.knownPadButtons = buttons;
        if (device.kind == kWheel)
            for (int port = 0; port < 2; ++port)
                if (calibratedAxes[port] && std::strcmp(descriptor, wheelCalibration[port].descriptor) == 0)
                    device.calibrationProfiles |= 1u << port;
        refresh_named();
    }
    return device.kind;
}

int remove_device(int id)
{
    const std::lock_guard lock(inputMutex);
    const auto it = devices.find(id);
    if (it == devices.end())
        return status(false);
    const auto *device = &it->second;
    const bool keyboardRemoved = device->alphabeticKeyboard || device->keys.any() || device->keyboardPorts;
    for (auto &p : ports) {
        if (p.pad == device)
            p.pad = nullptr;
        if (p.wheel == device)
            p.wheel = nullptr;
        if (p.externalPad == device)
            p.externalPad = nullptr;
        if (keyboardRemoved)
            p.gateLatched = false;
    }
    devices.erase(it);
    refresh_named();
    refresh_keyboard();
    if (ready)
        refresh();
    return status();
}

void reset_devices()
{
    const std::lock_guard lock(inputMutex);
    for (int port = 0; port < 2; ++port) {
        if (ports[port].padPublished)
            android_pad::submit(port, nullptr, true);
        ports[port] = {};
    }
    devices.clear();
    std::fill_n(named, kMaxDevices, nullptr);
    keyboard.reset();
}

void release_primary()
{
    const std::lock_guard lock(inputMutex);
    for (auto &[id, device] : devices)
        device.keyboardPorts &= ~1u;
    ports[0] = {};
    android_pad::submit(0, nullptr, true);
}

int motion(int id, const int axes[kAxes], unsigned axisMask, unsigned hat, unsigned wheelActivity, bool activity)
{
    const std::lock_guard lock(inputMutex);
    const auto it = devices.find(id);
    if (!ready || it == devices.end())
        return status();
    auto &device = it->second;
    for (int a = 0; a < kAxes; ++a)
        device.axes[a] = static_cast<int16_t>(std::clamp(axes[a], -32768, 32767));
    device.axisMask = axisMask;
    device.axisHat = hat & 15;
    if (device.calibrationProfiles) {
        const int port = wheel_port(device);
        for (int p = 0; p < 2; ++p) {
            if (!(device.calibrationProfiles & (1u << p)))
                continue;
            unsigned active = wheelActivity;
            const unsigned axes = calibratedAxes[p] & axisMask;
            for (int a = 0; a < kCalibratedWheelAxes; ++a) {
                const unsigned bit = 1u << a;
                if (!(axes & bit))
                    continue;
                const int16_t sample = wheelCalibration[p].apply(a, device.axes[a]);
                device.calibrated[p][a] = sample;
                // Judge takeover by the calibrated center/rest, not an
                // offset that the user has deliberately calibrated away.
                const bool moved = a == 0 ? std::abs(sample) >= 2556 : sample + 32768 >= 6161;
                active = moved ? active | bit : active & ~bit;
            }
            if (p == port)
                activity = active || device.axisHat;
        }
    }
    if (activity)
        assign(device);
    refresh();
    return status();
}

int button(int id, int pad, int joy, unsigned hat, int trigger, bool down, bool activity)
{
    const std::lock_guard lock(inputMutex);
    const auto it = devices.find(id);
    if (!ready || it == devices.end())
        return status();
    auto &device = it->second;
    const auto update = [down](auto &bits, unsigned mask) { bits = down ? bits | mask : bits & ~mask; };
    if (pad >= 0 && pad < kPadButtons) {
        update(device.padButtons, 1u << pad);
        device.knownPadButtons |= 1u << pad;
    }
    if (joy >= 0 && joy < static_cast<int>(device.buttons.size()))
        device.buttons[joy] = down;
    if (trigger >= 0 && trigger < 2) {
        update(device.triggerKeys, 1u << trigger);
        device.knownTriggerKeys |= 1u << trigger;
    }
    update(device.keyHat, hat & 15);
    if (down && activity)
        assign(device);
    refresh();
    return status();
}

int key(int id, int vk, bool down)
{
    if (vk <= 0 || vk > 255)
        return 0;
    const std::lock_guard lock(inputMutex);
    const auto it = devices.find(id);
    if (!ready || it == devices.end())
        return status(false);
    auto &device = it->second;
    const bool freshPress = down && !device.keys[vk];
    const bool gateKey = shifterKeys[vk];
    bool handled = gateKey;
    if (gateKey && freshPress && !debug_camera::holds_input()) {
        for (int port = 0; port < 2; ++port)
            for (int c = 0; c < kHShifterControlCount; ++c) {
                const auto &b = profiles[kHShifter1 + port].map[c][0];
                if (b.source == Source::key && b.index == vk)
                    ports[port].preferredKeyGate = c;
            }
    }
    if (!gateKey || !shifter_has_keys()) {
        for (int port = 0; port < 2; ++port) {
            if (driveKeys[port][vk]) {
                if (down)
                    device.keyboardPorts |= 1u << port;
                handled = true;
            }
            const auto &clutch = profiles[kController1 + port].map[PAD_CLUTCH][1];
            handled |= clutch.source == Source::key && clutch.index == vk;
            if (ports[port].wheel)
                for (int c = 0; c < kWheelControlCount; ++c) {
                    const auto &b = profiles[kWheel1 + port].map[c][1];
                    handled |= b.source == Source::key && b.index == vk;
                }
        }
    }
    handled |= device.keys[vk];
    if (handled) {
        device.keys.set(vk, down);
        refresh_keyboard();
        refresh();
    }
    return status(handled);
}

bool camera(int port, bool wheel, bool skipX, bool skipY, float *x, float *y)
{
    if (!valid_port(port))
        return false;
    const std::lock_guard lock(inputMutex);
    const auto &p = ports[port];
    if (!(wheel ? p.wheel != nullptr : has_pad(p)))
        return false;
    const int profile = (wheel ? kWheel1 : kController1) + port;
    const Mapping map(profile, wheel ? p.wheel : p.pad, drive_key_down);
    const int control = camera_control(profile);
    *x = skipX || debug_camera::holds_input() ? 0.0f : map.axis(profile, control, control + 1);
    *y = skipY || debug_camera::holds_input() ? 0.0f : map.axis(profile, control + 2, control + 3);
    return true;
}

} // namespace android_input

namespace wheel {

bool read(int port, State *out)
{
    if (!valid_port(port))
        return false;
    {
        const std::lock_guard lock(inputMutex);
        const auto *device = ports[port].wheel;
        if (!device)
            return false;
        *out = kNeutralWheel;
        if (debug_camera::holds_input())
            return true;
        const int profile = kWheel1 + port;
        const Mapping map(profile, device, drive_key_down);
        const float steer = map.axis(profile, WHEEL_STEER_LEFT, WHEEL_STEER_RIGHT);
        const float mag = apply_deadzone(std::abs(steer), deadzone(profile, 0) / 100.0f);
        out->x = 512 + static_cast<int>(std::lround(mag * (steer < 0 ? -512 : 511)));
        out->gas = std::lround(apply_deadzone(map.control(profile, WHEEL_GAS), deadzone(profile, 1) / 100.0f) * 255);
        out->brake = std::lround(apply_deadzone(map.control(profile, WHEEL_BRAKE), deadzone(profile, 2) / 100.0f) * 255);
        for (int i = 0; i < kWheelButtons; ++i)
            out->buttons[i] = map.control(profile, WHEEL_CROSS + i) >= 0.5f;
        const auto down = [&](int c) { return map.control(profile, c) >= 0.5f; };
        constexpr int hats[3][3] = {{7, 0, 1}, {6, 8, 2}, {5, 4, 3}};
        out->hat = hats[1 + down(WHEEL_DOWN) - down(WHEEL_UP)][1 + down(WHEEL_RIGHT) - down(WHEEL_LEFT)];
    }
    apply_cockpit_input(port, *out);
    return true;
}

bool connected(int port)
{
    if (!valid_port(port))
        return false;
    const std::lock_guard lock(inputMutex);
    return ports[port].wheel != nullptr;
}

bool preferred(int port)
{
    if (!valid_port(port))
        return false;
    const std::lock_guard lock(inputMutex);
    const auto &p = ports[port];
    return p.wheel && (!plays_with_controller(port) || !has_pad(p));
}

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
    const std::lock_guard lock(inputMutex);
    const auto &p = ports[player];
    const int profile = (wheel ? kWheel1 : kController1) + player;
    const int c = clutch_control(profile);
    const Mapping map(profile, wheel ? p.wheel : p.pad, drive_key_down);
    bool available = false;
    for (const auto &b : profiles[profile].map[c]) {
        const auto *source = map.device(b);
        if (b.source == Source::key)
            available |= key_down(b.index) || std::any_of(devices.begin(), devices.end(), [](const auto &entry) {
                return entry.second.alphabeticKeyboard;
            });
        else if (source && b.source == Source::pad_button)
            available |= (source->knownPadButtons & (1u << b.index)) != 0;
        else if (source && (b.source == Source::joy_axis || b.source == Source::pad_axis)) {
            available |= b.index < android_input::kAxes && (source->axisMask & (1u << b.index));
            if (b.source == Source::pad_axis && b.index >= kPadAxisLeftTrigger && b.index <= kPadAxisRightTrigger)
                available |= (source->knownTriggerKeys & (1u << (b.index - kPadAxisLeftTrigger))) != 0;
        } else if (source)
            available |= b.source == Source::joy_button || b.source == Source::joy_hat;
    }
    if (!available)
        return -1.0f;
    if (debug_camera::holds_input())
        return 0.0f;
    const float v = map.control(profile, c);
    return wheel ? apply_deadzone(v, deadzone(profile, kWheelClutchDeadzone) / 100.0f) : v;
}

int gate(int player)
{
    if (!valid_port(player))
        return -1;
    const std::lock_guard lock(inputMutex);
    return ports[player].gate;
}

bool gate_held(int player)
{
    if (!valid_port(player) || debug_camera::holds_input())
        return false;
    const std::lock_guard lock(inputMutex);
    return ports[player].gateHeld;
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
