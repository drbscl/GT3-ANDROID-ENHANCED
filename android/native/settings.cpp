#include "platform/log.h"
#include "platform/settings.h"
#include "platform/settings_ini.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace {
std::string g_directory;
std::string g_ini;

using Text = std::string_view;

Text trim(Text text)
{
    constexpr char whitespace[] = " \t\r";
    const size_t first = text.find_first_not_of(whitespace);
    return first == Text::npos ? Text{} : text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

bool matches(Text text, const char *name)
{
    return text.size() == strlen(name) && (text.empty() || strncasecmp(text.data(), name, text.size()) == 0);
}

bool section_name(Text line, Text &name)
{
    line = trim(line);
    const size_t end = line.find(']');
    if (line.empty() || line.front() != '[' || end == Text::npos)
        return false;
    name = trim(line.substr(1, end - 1));
    return true;
}

bool entry(Text line, Text &key, Text &value)
{
    line = trim(line);
    const size_t equal = line.find('=');
    if (line.empty() || line.front() == ';' || line.front() == '#' || equal == Text::npos)
        return false;
    key = trim(line.substr(0, equal));
    value = trim(line.substr(equal + 1));
    return !key.empty();
}

size_t copy_text(Text text, char *out, size_t capacity)
{
    if (!capacity)
        return 0;
    const size_t count = text.size() < capacity ? text.size() : capacity - 1;
    if (count)
        memcpy(out, text.data(), count);
    out[count] = '\0';
    return count;
}

struct Profile {
    std::string path;
    struct stat stamp{};
    std::vector<std::string> lines;
    bool exists = false;
    bool bom = false;

    struct Section {
        size_t first;
        size_t end;
        bool present;
    };

    Section section(const char *name) const
    {
        size_t first = Text::npos;
        for (size_t i = 0; i < lines.size(); ++i) {
            Text section;
            if (!section_name(lines[i], section))
                continue;
            if (first != Text::npos)
                return {first, i, true};
            if (matches(section, name))
                first = i + 1;
        }
        return first == Text::npos ? Section{lines.size(), lines.size(), false}
                                   : Section{first, lines.size(), true};
    }

    bool refresh(const char *filename)
    {
        if (filename[0] == '\0')
            return false;
        struct stat now{};
        const bool present = stat(filename, &now) == 0;
        if (!present && errno != ENOENT)
            return false;
        if (path == filename && exists == present &&
            (!present || (now.st_dev == stamp.st_dev && now.st_ino == stamp.st_ino &&
                          now.st_size == stamp.st_size && now.st_mtime == stamp.st_mtime)))
            return true;

        path.clear();
        lines.clear();
        bom = false;
        if (present) {
            std::ifstream file(filename);
            if (!file)
                return false;
            for (std::string line; std::getline(file, line); ) {
                if (lines.empty() && line.compare(0, 3, "\xef\xbb\xbf") == 0) {
                    bom = true;
                    line.erase(0, 3);
                }
                lines.push_back(std::move(line));
            }
            if (!file.eof() || file.bad())
                return false;
        }
        path = filename;
        stamp = now;
        exists = present;
        return true;
    }
};

std::mutex g_profile_mutex;
Profile g_profile;

// The launcher and game can run in separate processes. Lock the stable sidecar
// while merging an update; readers only see whole files after the rename.
class ProfileLock {
public:
    explicit ProfileLock(const char *path)
        : fd_(open((std::string(path) + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600))
    {
        if (fd_ < 0)
            return;
        int result;
        do {
            result = flock(fd_, LOCK_EX);
        } while (result < 0 && errno == EINTR);
        if (result < 0) {
            close(fd_);
            fd_ = -1;
        }
    }
    ~ProfileLock() { if (fd_ >= 0) close(fd_); }
    explicit operator bool() const { return fd_ >= 0; }
    ProfileLock(const ProfileLock &) = delete;
    ProfileLock &operator=(const ProfileLock &) = delete;

private:
    int fd_;
};

bool save_profile(Profile &profile, const char *path)
{
    std::string temporary = std::string(path) + ".XXXXXX";
    const int fd = mkstemp(temporary.data());
    if (fd < 0)
        return false;
    FILE *file = fdopen(fd, "wb");
    bool ok = file != nullptr;
    if (file) {
        if (profile.bom)
            ok = fputs("\xef\xbb\xbf", file) >= 0;
        for (const auto &line : profile.lines) {
            if (!ok || fwrite(line.data(), 1, line.size(), file) != line.size() || fputc('\n', file) == EOF) {
                ok = false;
                break;
            }
        }
        ok = fclose(file) == 0 && ok;
    } else {
        close(fd);
    }
    if (ok && rename(temporary.c_str(), path) == 0) {
        profile.exists = stat(path, &profile.stamp) == 0;
        return true;
    }
    unlink(temporary.c_str());
    return false;
}
} // namespace

namespace settings_ini {

const std::string &game_dir() { return g_directory; }
const std::string &ini_path() { return g_ini; }

size_t GetPrivateProfileStringA(const char *section, const char *key, const char *fallback, char *out,
                                size_t capacity, const char *path)
{
    const std::lock_guard<std::mutex> lock(g_profile_mutex);
    if (g_profile.refresh(path)) {
        const auto range = g_profile.section(section);
        for (size_t i = range.first; i < range.end; ++i) {
            Text found, value;
            if (!entry(g_profile.lines[i], found, value) || !matches(found, key))
                continue;
            if (value.size() >= 2 && (value.front() == '\'' || value.front() == '"') &&
                value.front() == value.back())
                value = value.substr(1, value.size() - 2);
            return copy_text(value, out, capacity);
        }
    }
    return copy_text(fallback, out, capacity);
}

int GetPrivateProfileIntA(const char *section, const char *key, int fallback, const char *path)
{
    char value[64];
    if (!GetPrivateProfileStringA(section, key, "", value, sizeof(value), path))
        return fallback;
    const char *digits = value + (value[0] == '-' || value[0] == '+');
    const int base = digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X') ? 16 : 10;
    char *end;
    const long number = strtol(value, &end, base);
    return end == value ? fallback : number < INT_MIN ? INT_MIN : number > INT_MAX ? INT_MAX : (int)number;
}

size_t GetPrivateProfileSectionA(const char *section, char *out, size_t capacity, const char *path)
{
    if (capacity)
        out[0] = '\0';
    if (capacity < 2)
        return 0;
    out[1] = '\0';
    const std::lock_guard<std::mutex> lock(g_profile_mutex);
    if (!g_profile.refresh(path))
        return 0;
    const auto range = g_profile.section(section);
    size_t used = 0;
    for (size_t i = range.first; i < range.end; ++i) {
        const Text line = trim(g_profile.lines[i]);
        Text key, value;
        if (!entry(line, key, value))
            continue;
        if (line.size() >= capacity - used - 1)
            break;
        used += copy_text(line, out + used, capacity - used) + 1;
        out[used] = '\0';
    }
    return used;
}

namespace {

bool set_key(const char *section, const char *key, const char *value)
{
    auto &lines = g_profile.lines;
    const auto range = g_profile.section(section);
    size_t i = range.first;
    for (; i < range.end; ++i) {
        Text found, previous;
        if (entry(lines[i], found, previous) && matches(found, key))
            break;
    }
    if (!value) {
        if (i == range.end)
            return false;
        lines.erase(lines.begin() + i);
    } else {
        std::string line = std::string(key) + '=' + value;
        if (i < range.end)
            lines[i] = std::move(line);
        else if (range.present)
            lines.insert(lines.begin() + i, std::move(line));
        else {
            if (!lines.empty() && !lines.back().empty())
                lines.emplace_back();
            lines.push_back(std::string("[") + section + ']');
            lines.push_back(std::move(line));
        }
    }
    return true;
}

template <class Edit> bool update_profile(const char *section, const char *path, Edit edit)
{
    if (path[0] == '\0')
        return false;
    const std::lock_guard<std::mutex> lock(g_profile_mutex);
    const ProfileLock fileLock(path);
    if (!fileLock || !g_profile.refresh(path)) {
        pclog::write("settings: cannot open %s for updating [%s]", path, section);
        return false;
    }
    if (!edit() || save_profile(g_profile, path))
        return true;
    g_profile.path.clear();
    pclog::write("settings: cannot save %s after updating [%s]", path, section);
    return false;
}

} // namespace

bool WritePrivateProfileStringA(const char *section, const char *key, const char *value, const char *path)
{
    return update_profile(section, path, [&] { return set_key(section, key, value); });
}

bool write_profile_keys(const char *section, const ProfileEdit *edits, size_t count, const char *path)
{
    return update_profile(section, path, [&] {
        bool changed = false;
        for (size_t i = 0; i < count; ++i)
            changed |= set_key(section, edits[i].key.c_str(), edits[i].value ? edits[i].value->c_str() : nullptr);
        return changed;
    });
}
} // namespace settings_ini

void settings::load_android(const char *files_dir)
{
    g_directory = files_dir && files_dir[0] == '/' ? files_dir : "";
    if (!g_directory.empty() && g_directory.back() != '/')
        g_directory += '/';
    g_ini = g_directory.empty() ? "" : g_directory + "gt3pc.ini";
    {
        const std::lock_guard<std::mutex> lock(g_profile_mutex);
        g_profile.path.clear();
    }
    load();
}
