#pragma once

#include "platform/input_map.h"
#include "platform/settings_ini.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace android_input {

constexpr int kCalibratedWheelAxes = 4;
constexpr int kCalibrationValues = 9;
constexpr int kMinCalibrationTravel = 2048;
constexpr char kWheelCalibrationKey[] = "AndroidMotionCalibration";

// These are endpoints from the Android adapter's canonical wheel axes, not
// firmware settings or a replacement for the shared input_map dead zones.
struct WheelCalibration {
    char descriptor[128]{};
    std::array<int, kCalibrationValues> values{};

    static constexpr int pedal_offset(int axis) { return 3 + 2 * (axis - 1); }

    unsigned axes() const
    {
        unsigned present = 0;
        if (values[1] - values[0] >= kMinCalibrationTravel && values[2] - values[1] >= kMinCalibrationTravel)
            present |= 1u;
        for (int axis = 1; axis < kCalibratedWheelAxes; ++axis) {
            const int i = pedal_offset(axis);
            if (values[i + 1] - values[i] >= kMinCalibrationTravel)
                present |= 1u << axis;
        }
        return present;
    }

    bool valid() const
    {
        if (!descriptor[0] || strpbrk(descriptor, ";\r\n"))
            return false;
        for (int value : values)
            if (value < -32768 || value > 32767)
                return false;
        const unsigned present = axes();
        if (!present || (!(present & 1) && (values[0] || values[1] || values[2])))
            return false;
        for (int axis = 1; axis < kCalibratedWheelAxes; ++axis) {
            const int i = pedal_offset(axis);
            if (!(present & (1u << axis)) && (values[i] || values[i + 1]))
                return false;
        }
        return true;
    }

    // Called only for recorded axes. Positive and negative steering each
    // have their own span; released pedals map exactly to the signed minimum.
    int16_t apply(int axis, int raw) const
    {
        const auto scale = [](int value, int from, int to, unsigned full) {
            const auto span = static_cast<unsigned>(to - from);
            const auto live = static_cast<unsigned>(std::clamp(value, from, to) - from);
            return static_cast<int>((live * full + span / 2) / span);
        };
        if (axis == 0) {
            const int center = values[1];
            return static_cast<int16_t>(raw < center ? scale(raw, values[0], center, 32768) - 32768
                                                     : scale(raw, center, values[2], 32767));
        }
        const int i = pedal_offset(axis);
        return static_cast<int16_t>(scale(raw, values[i], values[i + 1], 65535) - 32768);
    }
};

inline WheelCalibration load_wheel_calibration(const char *ini, int profile)
{
    WheelCalibration cal;
    char text[256];
    const size_t size = settings_ini::GetPrivateProfileStringA(input_map::profile_section(profile), kWheelCalibrationKey,
                                                               "", text, sizeof(text), ini);
    const char *separator = std::strchr(text, ';');
    if (!separator || size == sizeof(text) - 1 || static_cast<size_t>(separator - text) >= sizeof(cal.descriptor))
        return {};
    std::memcpy(cal.descriptor, text, separator - text);
    const char *field = separator + 1;
    for (size_t i = 0; i < cal.values.size(); ++i) {
        char *end;
        const long value = std::strtol(field, &end, 10);
        if (end == field || value < -32768 || value > 32767 || *end != (i + 1 == cal.values.size() ? '\0' : ';'))
            return {};
        cal.values[i] = static_cast<int>(value);
        field = end + 1;
    }
    return cal.valid() ? cal : WheelCalibration{};
}

inline bool write_wheel_calibration(const char *ini, int profile, const WheelCalibration *cal)
{
    const char *section = input_map::profile_section(profile);
    if (!cal)
        return settings_ini::WritePrivateProfileStringA(section, kWheelCalibrationKey, nullptr, ini);
    if (!cal->valid())
        return false;
    const auto &v = cal->values;
    char text[256];
    std::snprintf(text, sizeof(text), "%s;%d;%d;%d;%d;%d;%d;%d;%d;%d", cal->descriptor,
                  v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
    return settings_ini::WritePrivateProfileStringA(section, kWheelCalibrationKey, text, ini);
}

} // namespace android_input
