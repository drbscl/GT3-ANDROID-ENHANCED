#include "platform/language.h"
#include "platform/settings.h"

#include <atomic>

namespace settings {
namespace {
std::atomic<int> selected{kLanguageAuto};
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

} // namespace settings
