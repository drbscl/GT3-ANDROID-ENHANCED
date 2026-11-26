#pragma once

#include "platform/gamepad.h"

namespace android_pad {

// The UI submits a complete PS2 state with dead zones already applied. A null
// state disconnects a physical port (port zero is still a neutral touch pad).
// Replace the input source atomically, discarding any taps from the old one.
void submit(int port, const gamepad::State *state, bool replaceSource);

struct Motors {
    bool small;
    uint8_t large;
};
Motors motors(int port);

} // namespace android_pad
