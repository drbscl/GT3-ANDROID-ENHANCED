#pragma once

namespace android_host {

// Snapshot private overlays after the disc and settings load, before any game
// files are opened. discScope is the stable ID shared by launcher and game.
void configure(const char *filesDir, const char *discScope);

} // namespace android_host
