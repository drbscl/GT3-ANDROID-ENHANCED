#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace android_soundtrack {

inline constexpr std::string_view kImportPrefix = "host:soundtrack/";
inline constexpr uint32_t kMaxPlaylistBytes = 64u << 20;
inline constexpr uint32_t kMaxTrackBytes = 0xFFFFF800u;

inline bool is_import(std::string_view name) { return name.substr(0, kImportPrefix.size()) == kImportPrefix; }

// Optional trailer on the private playlist archive, ignored by the ADS
// decoder. It is present only after the player explicitly moves a race song.
inline constexpr std::string_view kRaceOrderFooter = "GT3AP:ordered-race:v1";
inline bool ordered_playlist(const uint8_t *image, size_t size)
{
    return size >= kRaceOrderFooter.size() &&
           std::string_view(reinterpret_cast<const char *>(image + size - kRaceOrderFooter.size()),
                            kRaceOrderFooter.size()) == kRaceOrderFooter;
}
void use_race_order(bool use);
bool uses_race_order();

// Before game startup, after the selected disc's native scope is known.
void configure(const std::string &files, const std::string &discScope);
std::vector<uint8_t> playlist_image();

} // namespace android_soundtrack
