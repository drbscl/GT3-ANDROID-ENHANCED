#include "soundtrack_android.h"

#include <cstdio>

namespace android_soundtrack {
namespace {
std::string playlistPath;
bool orderedRace;
}

void configure(const std::string &files, const std::string &discScope)
{
    playlistPath.clear();
    orderedRace = false;
    if (!files.empty() && !discScope.empty())
        playlistPath = files + "/soundtracks/" + discScope + "/playlist.inf";
}

std::vector<uint8_t> playlist_image()
{
    std::vector<uint8_t> bytes;
    FILE *file = playlistPath.empty() ? nullptr : std::fopen(playlistPath.c_str(), "rb");
    if (!file)
        return bytes;
    if (std::fseek(file, 0, SEEK_END) == 0) {
        const long size = std::ftell(file);
        if (size > 0 && static_cast<unsigned long>(size) <= kMaxPlaylistBytes && std::fseek(file, 0, SEEK_SET) == 0) {
            bytes.resize(size);
            if (std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size())
                bytes.clear();
        }
    }
    std::fclose(file);
    return bytes;
}

void use_race_order(bool use) { orderedRace = use; }
bool uses_race_order() { return orderedRace; }

} // namespace android_soundtrack
