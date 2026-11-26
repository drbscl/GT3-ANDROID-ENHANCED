#pragma once

namespace android_input {

enum DeviceKind { kKeyboard, kController, kWheel, kAuxiliary };
constexpr int kAxes = 16;
constexpr int kHandled = 1, kPrimary = 2;

// Called after settings::load_android() and before the game thread starts.
void load_profiles();
// Returns the effective device kind (an explicitly configured steering
// device can override discovery if Android reports a usable steering axis).
int add_device(int id, const char *name, const char *descriptor, int kind, bool canSteer, bool g27,
               bool alphabeticKeyboard, unsigned buttons);
int remove_device(int id);
void reset_devices();
void release_primary();

// Motion carries normalized signed joystick axes; buttons are independent
// of motion so a D-pad or a trigger key remains held between motion events.
// Raw activity survives remapping; known wheel axes may first be calibrated.
int motion(int id, const int axes[kAxes], unsigned axisMask, unsigned hat, unsigned wheelActivity, bool activity);
int button(int id, int pad, int joy, unsigned hat, int trigger, bool down, bool activity);
int key(int id, int vk, bool down);

// False means Android's touch sticks should supply the camera axes instead.
bool camera(int port, bool wheel, bool skipX, bool skipY, float *x, float *y);

} // namespace android_input
