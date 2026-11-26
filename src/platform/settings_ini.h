#pragma once

#include <stddef.h>
#include <optional>
#include <strings.h>
#include <string>

// Android implementation of the profile operations used by settings and input_map.
namespace settings_ini {

size_t GetPrivateProfileStringA(const char *section, const char *key, const char *fallback, char *out,
                                size_t capacity, const char *path);
int GetPrivateProfileIntA(const char *section, const char *key, int fallback, const char *path);
size_t GetPrivateProfileSectionA(const char *section, char *out, size_t capacity, const char *path);
bool WritePrivateProfileStringA(const char *section, const char *key, const char *value, const char *path);

struct ProfileEdit {
    std::string key;
    std::optional<std::string> value; // null clears the key
};
bool write_profile_keys(const char *section, const ProfileEdit *edits, size_t count, const char *path);

inline int _stricmp(const char *a, const char *b) { return strcasecmp(a, b); }
inline int _strnicmp(const char *a, const char *b, size_t n) { return strncasecmp(a, b, n); }

const std::string &game_dir();
const std::string &ini_path();

} // namespace settings_ini
