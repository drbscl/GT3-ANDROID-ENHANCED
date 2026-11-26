#pragma once

#include <stdint.h>

struct SndNativeBgmFrom;

namespace android_soundtrack {

// Checks that the local Android decoder can actually produce PCM from this file.
bool probe_mp3(int fd, int64_t bytes);

// Called by pdibgm after stopping the previous feeder. Decoder I/O runs on
// the native BGM feeder, and the caller releases it after stopping that feeder.
int start_mp3(const char *path, int loop, const SndNativeBgmFrom *from);
void release_mp3();

} // namespace android_soundtrack
