#pragma once

namespace memcard {

// Configure once before starting the game. Both card slots are backed by
// real directories under this existing app-private storage path.
bool configure_android_storage(const char *filesDirectory);

} // namespace memcard
