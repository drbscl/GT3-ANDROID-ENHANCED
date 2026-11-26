#pragma once

namespace memcard {

// Mount the launcher-selected card directories, or the original memcard1 and
// memcard2 directories before the launcher has created a slot assignment.
// An empty selection is an absent card. Call before starting the game.
bool configure_android_storage(const char *filesDirectory);

} // namespace memcard
