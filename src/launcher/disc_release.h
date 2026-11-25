#pragma once

#include <cstddef>
#include <string_view>

namespace disc_release {

enum class Version { us, eu, jp, data_only };

inline bool ascii_equal(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; };
    for (std::size_t i = 0; i < a.size(); ++i)
        if (fold(a[i]) != fold(b[i]))
            return false;
    return true;
}

inline std::string_view trim(std::string_view text)
{
    constexpr std::string_view whitespace = " \t\r\n";
    const auto first = text.find_first_not_of(whitespace);
    return first == text.npos ? std::string_view{} : text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

// SYSTEM.CNF: BOOT2 = cdrom0:\SCUS_971.02;1. The view borrows the config.
inline std::string_view boot_file(std::string_view cnf)
{
    while (!cnf.empty()) {
        const auto next = cnf.find('\n');
        const auto line = cnf.substr(0, next);
        const auto eq = line.find('=');
        if (eq != line.npos && ascii_equal(trim(line.substr(0, eq)), "BOOT2")) {
            auto path = line.substr(eq + 1);
            const auto sep = path.find_last_of("\\/:");
            if (sep != path.npos)
                path.remove_prefix(sep + 1);
            return trim(path.substr(0, path.find(';')));
        }
        if (next == cnf.npos)
            break;
        cnf.remove_prefix(next + 1);
    }
    return {};
}

inline Version version_of(std::string_view boot)
{
    if (ascii_equal(boot, "SCUS_971.02") || ascii_equal(boot, "PBPX_955.03"))
        return Version::us;
    if (ascii_equal(boot, "SCES_502.94"))
        return Version::eu;
    if (ascii_equal(boot, "SCPS_150.09"))
        return Version::jp;
    return Version::data_only;
}

inline const char *default_language(Version version)
{
    switch (version) {
    case Version::us: return "US";
    case Version::eu: return "BR";
    case Version::jp: return "JP";
    case Version::data_only: return "";
    }
    return "";
}

} // namespace disc_release
