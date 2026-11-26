#pragma once

namespace android_input {

// The Java dispatcher first checks that this is a nonvirtual joystick with
// a usable steering range. The profile selects its Android axis mapping.
enum WheelProfile {
    kNotWheel,
    kWheelAxis,
    kLogitechYRz,
    kLogitechThreePedals,
    kLogitechYZ,
};
int wheel_profile(int vendor, int product, bool hasWheelAxis, bool hasXAxis);

// One snapshot per assigned player port. Steering is 0..1023 (512 centered),
// pedals are 0..255 pressed, buttons use the Driving Force report order, and
// hat is 0 (up) through 7 clockwise, or 8 (released). On disconnect the rest
// of the snapshot is ignored. Clutch and gate are -1 when not mapped; gate
// 0 is neutral, 1..9 are forward gears and 10 is reverse.
void submit_wheel(int port, bool connected, int steering, int gas, int brake,
                  int buttons, int hat, int clutch, int gate, bool gateHeld);
void submit_controller_clutch(int port, int value);

// A key press selects a gear until the next press or a physical shifter
// takes over. A gate of -1 clears this input source, e.g. on loss of focus.
void submit_keyboard_gate(int port, int gate, bool down);

} // namespace android_input
