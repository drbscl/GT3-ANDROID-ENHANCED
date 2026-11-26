#include "pad.h"
#include "device_input.h"
#include "libpad.h"
#include "platform/debug_camera.h"
#include "platform/pad_pc.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>

namespace {

constexpr int kDigital = 4, kDualShock = 7;
constexpr gamepad::State kNeutral{0, {128, 128, 128, 128}, {}};
constexpr unsigned kPressureBits[]{5, 7, 4, 6, 12, 13, 14, 15, 10, 11, 8, 9};

struct Port {
    gamepad::State state = kNeutral;
    uint16_t pending = 0, readTaps = 0, lastButtons = 0;
    uint8_t align[6]{0, 1, 0xff, 0xff, 0xff, 0xff};
    android_pad::Motors motors{};
    bool connected = false, open = false, analog = true, pressure = true;
};
std::mutex mutex;
std::array<Port, 2> ports;
bool hold;

Port *lookup(int port, int slot = 0)
{
    return slot == 0 && port >= 0 && port < static_cast<int>(ports.size()) ? &ports[port] : nullptr;
}

bool ready(int port, const Port *p)
{
    return p && p->open && (port == 0 || p->connected);
}

void close(Port &p)
{
    p = Port{};
}

} // namespace

namespace android_pad {

void submit(int port, const gamepad::State *state, bool replaceSource)
{
    if (port == 0 && !state)
        reset_overlay_keys();
    const std::lock_guard lock(mutex);
    auto *p = lookup(port);
    if (!p)
        return;
    if (replaceSource || !state || !p->connected) {
        p->state = kNeutral;
        p->pending = p->readTaps = p->lastButtons = 0;
        p->motors = {};
    }
    if (state) {
        p->pending |= state->buttons & ~p->state.buttons;
        p->state = *state;
    }
    p->connected = state != nullptr;
}

gamepad::State raw_state(int port)
{
    const std::lock_guard lock(mutex);
    const auto *p = lookup(port);
    return p && p->connected ? p->state : kNeutral;
}

Motors motors(int port)
{
    const std::lock_guard lock(mutex);
    const auto *p = lookup(port);
    return p ? p->motors : Motors{};
}

} // namespace android_pad

namespace pad_pc {

void hold_reads(bool on) { hold = on; }
bool holding() { return hold; }

void take_taps()
{
    const std::lock_guard lock(mutex);
    for (auto &p : ports) {
        p.readTaps = p.pending;
        p.pending = 0;
    }
}

void camera(int port, bool wheel, bool skipX, bool skipY, float *x, float *y)
{
    if (android_input::camera(port, wheel, skipX, skipY, x, y))
        return;
    const std::lock_guard lock(mutex);
    const auto *p = lookup(port);
    *x = *y = 0;
    if (!p || !p->connected || wheel || debug_camera::holds_input())
        return;
    const auto axis = [](uint8_t v) {
        return (v - 128) / (v < 128 ? 128.0f : 127.0f);
    };
    if (!skipX)
        *x = axis(p->state.sticks[0]);
    if (!skipY)
        *y = axis(p->state.sticks[1]);
}

} // namespace pad_pc

extern "C" {

// There is no padman task: this device's synchronous replies are ready as
// soon as the game opens the port.
int scePadInit(int) { return 1; }
int pad_rpc_cmd_0x14(int arg) { return arg == 0; }

int scePadEnd()
{
    const std::lock_guard lock(mutex);
    for (auto &p : ports)
        close(p);
    return 1;
}

int scePadPortOpen(int port, int slot, u128 *)
{
    const std::lock_guard lock(mutex);
    auto *p = lookup(port, slot);
    if (!p || p->open)
        return 0;
    p->open = true;
    return 1;
}

int scePadPortClose(int port, int slot)
{
    const std::lock_guard lock(mutex);
    auto *p = lookup(port, slot);
    if (!p || !p->open)
        return 0;
    close(*p);
    return 1;
}

int scePadRead(int port, int slot, unsigned char *data)
{
    const std::lock_guard lock(mutex);
    auto *p = lookup(port, slot);
    if (!ready(port, p))
        return 0;
    gamepad::State state = p->state;
    state.buttons |= p->readTaps;
    const unsigned pressed = state.buttons & ~p->lastButtons;
    p->lastButtons = state.buttons;
    android_pad::filter_overlays(port, state, pressed);
    const uint16_t active = state.buttons;
    const uint16_t released = ~active;
    std::memset(data, 0, 32);
    data[1] = !p->analog ? 0x41 : p->pressure ? 0x79 : 0x73;
    data[2] = static_cast<uint8_t>(released);
    data[3] = static_cast<uint8_t>(released >> 8);
    if (p->analog)
        std::copy_n(state.sticks, 4, data + 4);
    if (p->analog && p->pressure)
        for (unsigned i = 0; i < std::size(kPressureBits); ++i) {
            const uint16_t bit = 1u << kPressureBits[i];
            // Analog trigger pressure is meaningful (even below button
            // threshold); a completed short tap supplies full pressure.
            const auto pressure = state.pressure[i];
            data[8 + i] = pressure ? pressure : active & bit ? 255 : 0;
        }
    return 32;
}

int scePadGetState(int port, int slot)
{
    const std::lock_guard lock(mutex);
    return ready(port, lookup(port, slot)) ? scePadStateStable : scePadStateDiscon;
}

int scePadGetReqState(int port, int slot)
{
    return scePadGetState(port, slot) == scePadStateStable ? scePadReqStateComplete : scePadReqStateFaild;
}

int scePadInfoMode(int port, int slot, int term, int offs)
{
    const std::lock_guard lock(mutex);
    const auto *p = lookup(port, slot);
    if (!ready(port, p))
        return 0;
    switch (term) {
    case InfoModeCurID:
    case InfoModeCurExID: return p->analog ? kDualShock : kDigital;
    case InfoModeCurExOffs: return p->analog;
    case InfoModeIdTable: return offs == -1 ? 2 : offs == 0 ? kDigital : offs == 1 ? kDualShock : 0;
    default: return 0;
    }
}

int scePadSetMainMode(int port, int slot, int offs, int)
{
    const std::lock_guard lock(mutex);
    auto *p = lookup(port, slot);
    if (!ready(port, p) || (offs != 0 && offs != 1))
        return 0;
    p->analog = offs == 1;
    return 1;
}

int scePadInfoPressMode(int port, int slot)
{
    return scePadGetState(port, slot) == scePadStateStable;
}

int scePadEnterPressMode(int port, int slot)
{
    const std::lock_guard lock(mutex);
    auto *p = lookup(port, slot);
    if (!ready(port, p) || !p->analog)
        return 0;
    p->pressure = true;
    return 1;
}

int scePadInfoAct(int port, int slot, int actno, int term)
{
    if (scePadGetState(port, slot) != scePadStateStable)
        return 0;
    if (actno < 0)
        return 2;
    if (actno > 1)
        return 0;
    switch (term) {
    case InfoActFunc: return 1;
    case InfoActSub:
    case InfoActSize: return actno;
    case InfoActCurr: return actno == 0 ? 10 : 20;
    default: return 0;
    }
}

int scePadSetActAlign(int port, int slot, const unsigned char *data)
{
    const std::lock_guard lock(mutex);
    auto *p = lookup(port, slot);
    if (!ready(port, p))
        return 0;
    std::copy_n(data, 6, p->align);
    return 1;
}

int scePadSetActDirect(int port, int slot, const unsigned char *data)
{
    const std::lock_guard lock(mutex);
    auto *p = lookup(port, slot);
    if (!ready(port, p))
        return 0;
    p->motors = {};
    if (p->connected)
        for (unsigned i = 0; i < std::size(p->align); ++i) {
            if (p->align[i] == 0)
                p->motors.small = data[i] != 0;
            else if (p->align[i] == 1)
                p->motors.large = data[i];
        }
    return 1;
}

} // extern "C"
