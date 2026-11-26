#include "platform/language.h"
#include "platform/settings.h"

#include <algorithm>
#include <atomic>

namespace settings {
namespace {
std::atomic<int> selected{kLanguageAuto};
std::atomic<bool> skipIntro{false};
std::atomic<int> volumes[kVolumeCount] = {
    {kVolumeDefaults[0]}, {kVolumeDefaults[1]}, {kVolumeDefaults[2]},
    {kVolumeDefaults[3]}, {kVolumeDefaults[4]}, {kVolumeDefaults[5]}
};
}

int language()
{
    return selected.load(std::memory_order_relaxed);
}

void set_language(int lang)
{
    if (lang >= kLanguageAuto && lang < ::language::kCount)
        selected.store(lang, std::memory_order_relaxed);
}

bool skip_intro()
{
    return skipIntro.load(std::memory_order_relaxed);
}

void set_skip_intro(bool skip)
{
    skipIntro.store(skip, std::memory_order_relaxed);
}

int volume_default(Volume v)
{
    const int i = static_cast<int>(v);
    return i >= 0 && i < kVolumeCount ? kVolumeDefaults[i] : 100;
}

int volume(Volume v)
{
    const int i = static_cast<int>(v);
    return i >= 0 && i < kVolumeCount ? volumes[i].load(std::memory_order_relaxed) : 100;
}

void set_volume(Volume v, int percent)
{
    const int i = static_cast<int>(v);
    if (i >= 0 && i < kVolumeCount)
        volumes[i].store(std::clamp(percent, 0, 100), std::memory_order_relaxed);
}

} // namespace settings
