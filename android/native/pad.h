#pragma once

#include "platform/gamepad.h"

namespace android_pad {

// The UI submits a complete PS2 state with dead zones already applied. A null
// state disconnects a physical port (port zero is still a neutral touch pad).
// Replace the input source atomically, discarding any taps from the old one.
void submit(int port, const gamepad::State *state, bool replaceSource);

// The debug camera reads the controls before they are hidden from the game.
gamepad::State raw_state(int port);
// Applies the game overlay's input capture to a packet read by the game.
void filter_overlays(int port, gamepad::State &state, unsigned pressed);
// Clear keyboard flight input when the Activity loses focus.
void reset_overlay_keys();

struct Motors {
    bool small;
    uint8_t large;
};
Motors motors(int port);

} // namespace android_pad
