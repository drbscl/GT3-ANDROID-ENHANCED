#pragma once

#include "platform/settings_ini.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <string_view>
#include <vector>

namespace android_host {

constexpr size_t kMaxMods = 256;

struct ModConfig {
    std::string id; // UUID hex, managed under filesDir/mods, never a filesystem path
    bool enabled;
};

inline bool hex_digit(char c)
{
    return ('0' <= c && c <= '9') || ('a' <= c && c <= 'f');
}

inline std::string_view trim(std::string_view text)
{
    constexpr std::string_view spaces = " \t\r\n";
    const auto first = text.find_first_not_of(spaces);
    return first == text.npos ? std::string_view{} : text.substr(first, text.find_last_not_of(spaces) - first + 1);
}

inline std::vector<ModConfig> read_mods()
{
    // Reading the whole section at once is the counterpart to the launcher's
    // batch write: a game boot never combines two different orders.
    char section[kMaxMods * 80 + 64];
    const size_t length = settings_ini::GetPrivateProfileSectionA("Mods", section, sizeof(section),
                                                                  settings_ini::ini_path().c_str());
    struct Row { std::string_view id; bool enabled = true; };
    std::array<Row, kMaxMods> rows;
    size_t count = 0;
    for (const char *p = section; p < section + length; p += std::strlen(p) + 1) {
        const std::string_view line(p);
        const auto eq = line.find('=');
        if (eq == line.npos)
            continue;
        const auto key = trim(line.substr(0, eq));
        auto value = trim(line.substr(eq + 1));
        if (value.size() >= 2 && (value.front() == '\'' || value.front() == '"') && value.back() == value.front())
            value = value.substr(1, value.size() - 2);
        if (key.size() == 5 && strncasecmp(key.data(), "Count", 5) == 0) {
            size_t n;
            if (!value.empty()) {
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, n);
                if (parsed.ec == std::errc{} && parsed.ptr == end)
                    count = std::min(n, kMaxMods);
            }
            continue;
        }
        if (key.size() <= 3 || strncasecmp(key.data(), "Mod", 3) != 0)
            continue;
        size_t i = 3, number = 0;
        while (i < key.size() && key[i] >= '0' && key[i] <= '9' && number <= kMaxMods)
            number = number * 10 + (key[i++] - '0');
        if (!number || number > kMaxMods)
            continue;
        auto &row = rows[number - 1];
        if (i == key.size() && value.size() == 32 && std::all_of(value.begin(), value.end(), hex_digit))
            row.id = value;
        else if (key.size() - i == 2 && strncasecmp(key.data() + i, "On", 2) == 0)
            row.enabled = value.size() == 2 && strncasecmp(value.data(), "on", 2) == 0;
    }
    std::vector<ModConfig> result;
    result.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (!rows[i].id.empty() && std::none_of(result.begin(), result.end(), [&](const auto &mod) {
                return mod.id == rows[i].id;
            }))
            result.push_back({std::string(rows[i].id), rows[i].enabled});
    }
    return result;
}

} // namespace android_host
