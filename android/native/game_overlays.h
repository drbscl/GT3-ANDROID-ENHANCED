#pragma once

#include "platform/ui_text.h"

#include <array>
#include <string>

namespace android_overlays {

// Values are shared with the Activity's overlay controls.
enum Control {
    kSongToggle, kSongPrevious, kSongNext, kDebugToggle, kMonitorCycle,
    kCockpitToggle, kCustomEdit, kAxisPrevious, kAxisNext, kAdjustLess,
    kAdjustMore, kSave, kCancel, kReset, kCustomNewGlobal, kCustomNewCar, kCustomDelete,
};

// True when the game context accepted the action.
bool control(int action);
// Android KeyEvent codes for keyboard flight controls, only while the camera is active.
bool debug_key(int keyCode, bool down);

// Notice, song, challenge, camera editor and frame monitor; empty hides a panel.
enum Panel { kNotice, kSong, kChallenge, kCamera, kMonitor, kPanelCount };
std::array<std::string, kPanelCount> snapshot();
using ui_text::utf16;

} // namespace android_overlays
