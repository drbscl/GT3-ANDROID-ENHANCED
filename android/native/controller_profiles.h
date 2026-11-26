#pragma once

#include "platform/input_map.h"
#include "platform/settings_ini.h"

namespace android_input {

inline bool has_mapping(const char *ini, int profile, int control)
{
    char value[2];
    settings_ini::GetPrivateProfileStringA(input_map::profile_section(profile),
                                           input_map::control(profile, control).key,
                                           "\x01", value, sizeof(value), ini);
    return value[0] != '\x01';
}

constexpr int g27_gate_button(int gate)
{
    using namespace input_map;
    return gate == HS_REVERSE ? 18 : gate >= HS_GEAR1 && gate <= HS_GEAR6 ? gate + 11 : -1;
}

// Android presents known wheel pedals as canonical axes (1 gas, 2 brake,
// 3 clutch). Keep explicit overrides, including an explicitly empty slot.
// Return the gears still eligible for the G27's built-in shifter mapping.
inline unsigned apply_android_defaults(const char *ini, int profile, input_map::Profile &p)
{
    using namespace input_map;
    if (is_wheel(profile)) {
        for (int axis = 1; axis <= 3; ++axis) {
            const int control = axis == 1 ? WHEEL_GAS : axis == 2 ? WHEEL_BRAKE : WHEEL_CLUTCH;
            if (!has_mapping(ini, profile, control))
                p.map[control][0] = {Source::joy_axis, static_cast<uint8_t>(axis), 2, 0};
        }
    } else if (profile == kController1 && !has_mapping(ini, profile, PAD_CLUTCH)) {
        p.map[PAD_CLUTCH][0] = {Source::pad_button, 15, 0, 0}; // BUTTON_C (misc1)
        p.map[PAD_CLUTCH][1] = {Source::key, 0x20, 0, 0};      // Space
    } else if (is_hshifter(profile)) {
        unsigned automatic = 0;
        for (int gate = 0; gate < kHShifterControlCount; ++gate) {
            if (has_mapping(ini, profile, gate))
                continue;
            if (g27_gate_button(gate) >= 0)
                automatic |= 1u << gate;
            if (profile == kHShifter1) {
                const auto vk = static_cast<uint8_t>(gate == HS_REVERSE ? 0x6d : 0x60 + gate);
                p.map[gate][0] = {Source::key, vk, 0, 0};
            }
        }
        return automatic;
    }
    return 0;
}

} // namespace android_input
