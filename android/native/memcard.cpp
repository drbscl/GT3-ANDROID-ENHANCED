#include "memcard_android.h"
#include "platform/memcard.h"
#include "platform/log.h"
#include "sifdev.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fcntl.h>
#include <fnmatch.h>
#include <mutex>
#include <string_view>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <utility>

namespace memcard {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr int kNoCard = -10, kCapacity = 8000;
constexpr int kJst = 9 * 3600;
constexpr char kAttr[] = "user.gt3.mc_attr", kCreate[] = "user.gt3.mc_create";
// Keep the on-disk contract in sync with SaveCardStore.java.
constexpr char kCardDirectory[] = "save-cards", kSlotFile[] = "save-card-slots";
constexpr char kLockFile[] = "save-cards.lock";
constexpr std::array<std::string_view, 2> kLegacy = {"memcard1", "memcard2"};
constexpr size_t kMaxCardName = 64;

struct Slot {
    fs::path root;
    bool reported = false;
    std::vector<sceMcTblGetDir> listing;
    size_t next = 0;
};
struct Handle {
    int fd = -1, port = 0;
    bool writer = false;
};
std::mutex mutex;
std::array<Slot, 2> cards;
std::array<Handle, 16> handles;
int storageLock = -1; // Held until the game process exits.
Clock::time_point lastChange = Clock::time_point::min();

bool valid(int port, int slot) { return port >= 0 && port < int(cards.size()) && slot == 0; }
void changed() { lastChange = Clock::now(); }

int check_card(int port, int slot)
{
    if (!valid(port, slot) || cards[port].root.empty())
        return kNoCard;
    std::error_code error;
    if (!fs::is_directory(fs::symlink_status(cards[port].root, error))) {
        cards[port].reported = false;
        return sceMcResNoFormat;
    }
    return cards[port].reported ? 0 : sceMcResChangedCard;
}

bool component(std::string_view name)
{
    return !name.empty() && name.size() < sizeof(sceMcTblGetDir::EntryName) && name != "." && name != ".." &&
           name.find_first_of("/\\:") == name.npos;
}

// Accept the PS2's absolute card paths but never host absolute paths, parent
// components, or symlinks inside a card.
fs::path path(int port, std::string_view tail)
{
    fs::path result = cards[port].root;
    while (!tail.empty()) {
        const size_t separator = tail.find_first_of("/\\");
        const auto part = tail.substr(0, separator);
        if (!part.empty()) {
            if (!component(part))
                return {};
            result /= part;
            std::error_code error;
            if (fs::is_symlink(fs::symlink_status(result, error)))
                return {};
        }
        if (separator == tail.npos)
            break;
        tail.remove_prefix(separator + 1);
    }
    return result;
}

int count_entries(const fs::path &dir)
{
    int entries = 2; // . and ..
    std::error_code error;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error))
        ++entries;
    return entries;
}

int64_t clusters(int64_t bytes) { return (bytes + 1023) / 1024; }
int64_t used_clusters(const fs::path &dir)
{
    int entries = 2;
    int64_t used = 0;
    std::error_code error;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
        ++entries;
        const auto status = it->symlink_status(error);
        if (fs::is_directory(status))
            used += used_clusters(it->path());
        else if (fs::is_regular_file(status)) {
            const auto bytes = it->file_size(error);
            if (!error)
                used += clusters(bytes);
        }
    }
    return error ? kCapacity : used + (entries + 1) / 2;
}

int free_clusters(int port) { return static_cast<int>(std::max<int64_t>(0, kCapacity - used_clusters(cards[port].root))); }

sceMcStDateTime card_date(time_t seconds)
{
    seconds += kJst;
    std::tm date{};
    if (!gmtime_r(&seconds, &date))
        return {};
    return {0, static_cast<uint8_t>(date.tm_sec), static_cast<uint8_t>(date.tm_min),
            static_cast<uint8_t>(date.tm_hour), static_cast<uint8_t>(date.tm_mday),
            static_cast<uint8_t>(date.tm_mon + 1), static_cast<uint16_t>(date.tm_year + 1900)};
}

time_t time_from(const sceMcStDateTime &date)
{
    std::tm t{};
    t.tm_year = date.Year - 1900;
    t.tm_mon = date.Month - 1;
    t.tm_mday = date.Day;
    t.tm_hour = date.Hour;
    t.tm_min = date.Min;
    t.tm_sec = date.Sec;
    return timegm(&t) - kJst;
}

sceMcTblGetDir entry(const fs::path &file, std::string_view name, const struct stat &st)
{
    sceMcTblGetDir record{};
    const bool dir = S_ISDIR(st.st_mode);
    record.FileSizeByte = dir ? count_entries(file) : std::min<off_t>(st.st_size, INT_MAX);
    record.AttrFile = sceMcFileAttrExists | sceMcFileAttrReadable | sceMcFileAttrWriteable | sceMcFileAttrClosed |
                      (dir ? sceMcFileAttrSubdir : sceMcFileAttrFile);
    uint16_t attr;
    if (getxattr(file.c_str(), kAttr, &attr, sizeof(attr)) == sizeof(attr))
        record.AttrFile = (record.AttrFile & (sceMcFileAttrSubdir | sceMcFileAttrFile | sceMcFileAttrExists)) |
                          (attr & ~(sceMcFileAttrSubdir | sceMcFileAttrFile | sceMcFileAttrExists));
    record._Modify = card_date(st.st_mtime);
    if (getxattr(file.c_str(), kCreate, &record._Create, sizeof(record._Create)) != sizeof(record._Create))
        record._Create = card_date(st.st_ctime);
    std::memcpy(record.EntryName, name.data(), std::min(name.size(), sizeof(record.EntryName) - 1));
    return record;
}

Handle *handle(int fd)
{
    return fd >= 0 && size_t(fd) < handles.size() && handles[fd].fd >= 0 ? &handles[fd] : nullptr;
}

std::string fold(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return s;
}

int rename_file(const fs::path &from, std::string_view name)
{
    if (!component(name))
        return sceMcResDeniedPermit;
    const auto to = from.parent_path() / name;
    std::error_code error;
    if (fs::exists(fs::symlink_status(to, error)))
        return sceMcResNoEntry;
    fs::rename(from, to, error);
    if (error)
        return sceMcResDeniedPermit;
    changed();
    return 0;
}

bool card_name(std::string_view name)
{
    return !name.empty() && name.size() <= kMaxCardName && name.front() != '.' &&
           name.back() != '.' && name.back() != ' ' &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) {
               return c < 32 || c == 127 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos;
           });
}

bool existing_directory(const fs::path &path, bool &exists)
{
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found || error == std::errc::no_such_file_or_directory) {
        exists = false;
        return true;
    }
    exists = fs::is_directory(status);
    return !error && exists;
}

bool mount_paths(const fs::path &files, std::array<fs::path, 2> &roots)
{
    const auto config = files / kSlotFile;
    const int fd = ::open(config.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        if (errno != ENOENT)
            return false;
        for (size_t i = 0; i < roots.size(); ++i) {
            roots[i] = files / kLegacy[i];
            std::error_code error;
            fs::create_directory(roots[i], error);
            bool exists;
            if (error || !existing_directory(roots[i], exists) || !exists)
                return false;
        }
        return true;
    }
    struct stat st{};
    char buffer[2 * (kMaxCardName + 1) + 1];
    size_t used = 0;
    bool ok = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
    while (ok && used < sizeof(buffer)) {
        const ssize_t n = ::read(fd, buffer + used, sizeof(buffer) - used);
        if (n == 0)
            break;
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            ok = false;
        else
            used += static_cast<size_t>(n);
    }
    ::close(fd);
    if (!ok || used == sizeof(buffer))
        return false;

    std::string_view text(buffer, used);
    const auto directory = files / kCardDirectory;
    for (auto &root : roots) {
        const size_t end = text.find('\n');
        if (end == text.npos)
            return false;
        const auto name = text.substr(0, end);
        text.remove_prefix(end + 1);
        if (name.empty())
            continue;
        if (!card_name(name))
            return false;
        bool exists;
        const bool legacy = std::find(kLegacy.begin(), kLegacy.end(), name) != kLegacy.end();
        if (!legacy) {
            if (!existing_directory(directory, exists))
                return false;
            if (!exists)
                continue;
        }
        auto selected = (legacy ? files : directory) / name;
        if (!existing_directory(selected, exists))
            return false;
        if (exists)
            root = std::move(selected);
    }
    return text.empty();
}
} // namespace

bool configure_android_storage(const char *filesDirectory)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!filesDirectory || std::any_of(handles.begin(), handles.end(), [](const Handle &h) { return h.fd >= 0; }))
        return false;
    std::error_code error;
    const auto files = fs::canonical(filesDirectory, error);
    if (error || !files.is_absolute() || !fs::is_directory(files, error))
        return false;
    if (storageLock < 0) {
        const auto path = files / kLockFile;
        const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
        if (fd < 0)
            return false;
        struct stat st{};
        struct flock fileLock{};
        fileLock.l_type = F_WRLCK;
        fileLock.l_whence = SEEK_SET;
        // FileChannel.tryLock in the launcher uses the same POSIX record lock.
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || ::fcntl(fd, F_SETLK, &fileLock) != 0) {
            ::close(fd);
            return false;
        }
        storageLock = fd;
    }
    std::array<fs::path, 2> roots;
    if (!mount_paths(files, roots)) {
        ::close(storageLock);
        storageLock = -1;
        return false;
    }
    for (size_t i = 0; i < roots.size(); ++i)
        cards[i] = Slot{std::move(roots[i]), false, {}, 0};
    return true;
}

void init()
{
    std::lock_guard<std::mutex> lock(mutex);
    for (auto &card : cards)
        card.reported = false;
}

int get_slot_max(int port) { return valid(port, 0) ? 1 : 0; }

int get_info(int port, int slot, int *type, int *freeClusters, int *format)
{
    std::lock_guard<std::mutex> lock(mutex);
    const int status = check_card(port, slot);
    const bool present = status == 0 || status == sceMcResChangedCard;
    if (type) *type = present ? sceMcTypePS2 : sceMcTypeNoCard;
    if (freeClusters) *freeClusters = present ? free_clusters(port) : 0;
    if (format) *format = present ? 1 : 0;
    if (present)
        cards[port].reported = true;
    return status;
}

int open(int port, int slot, const char *name, int mode)
{
    if (mode & sceMcFileCreateDir)
        return mkdir(port, slot, name);
    std::lock_guard<std::mutex> lock(mutex);
    if (const int status = check_card(port, slot))
        return status;
    const auto file = path(port, name ? name : "");
    if (file.empty() || file == cards[port].root)
        return sceMcResNoEntry;
    const auto next = std::find_if(handles.begin(), handles.end(), [](const Handle &h) { return h.fd < 0; });
    if (next == handles.end())
        return sceMcResUpLimitHandle;
    const int rw = mode & 3;
    // The original save worker retries with SCE_CREAT alone, then writes.
    const bool createOnly = !rw && (mode & SCE_CREAT);
    const int access = rw == SCE_RDWR || createOnly ? O_RDWR : rw == SCE_WRONLY ? O_WRONLY : O_RDONLY;
    int flags = access;
    if (mode & SCE_CREAT) flags |= O_CREAT;
    if (mode & SCE_TRUNC) flags |= O_TRUNC;
    const int fd = ::open(file.c_str(), flags | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return sceMcResNoEntry;
    struct stat st{};
    if (::fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return sceMcResNoEntry;
    }
    *next = Handle{fd, port, access != O_RDONLY};
    if (next->writer) changed();
    return static_cast<int>(next - handles.begin());
}

int close(int fd)
{
    std::lock_guard<std::mutex> lock(mutex);
    auto *h = handle(fd);
    if (!h)
        return sceMcResDeniedPermit;
    const int sync = h->writer ? ::fsync(h->fd) : 0;
    const int result = ::close(h->fd);
    if (h->writer) changed();
    *h = {};
    return sync || result ? sceMcResDeniedPermit : 0;
}

int seek(int fd, int offset, int origin)
{
    std::lock_guard<std::mutex> lock(mutex);
    const auto *h = handle(fd);
    const auto result = h ? ::lseek(h->fd, offset, origin == SCE_SEEK_END ? SEEK_END :
                                                  origin == SCE_SEEK_CUR ? SEEK_CUR : SEEK_SET) : -1;
    return result >= 0 && result <= INT_MAX ? static_cast<int>(result) : sceMcResDeniedPermit;
}

int read(int fd, void *buf, int size)
{
    std::lock_guard<std::mutex> lock(mutex);
    const auto *h = handle(fd);
    if (!h || size < 0)
        return sceMcResDeniedPermit;
    ssize_t result;
    do { result = ::read(h->fd, buf, size); } while (result < 0 && errno == EINTR);
    return result < 0 ? sceMcResDeniedPermit : static_cast<int>(result);
}

int write(int fd, const void *buf, int size)
{
    std::lock_guard<std::mutex> lock(mutex);
    const auto *h = handle(fd);
    if (!h || !h->writer || size < 0)
        return sceMcResDeniedPermit;
    struct stat st{};
    const off_t position = ::lseek(h->fd, 0, SEEK_CUR);
    if (position < 0 || ::fstat(h->fd, &st) != 0)
        return sceMcResDeniedPermit;
    const int64_t end = int64_t(position) + size;
    if (end > st.st_size && clusters(end) - clusters(st.st_size) > free_clusters(h->port))
        return sceMcResFullDevice;
    ssize_t result;
    do { result = ::write(h->fd, buf, size); } while (result < 0 && errno == EINTR);
    if (result > 0) changed();
    return result < 0 ? (errno == ENOSPC ? sceMcResFullDevice : sceMcResDeniedPermit) : static_cast<int>(result);
}

int mkdir(int port, int slot, const char *name)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (const int status = check_card(port, slot))
        return status;
    const auto dir = path(port, name ? name : "");
    if (dir.empty() || ::mkdir(dir.c_str(), 0700) != 0)
        return errno == ENOSPC ? sceMcResFullDevice : sceMcResNoEntry;
    changed();
    return 0;
}

int remove(int port, int slot, const char *name)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (const int status = check_card(port, slot))
        return status;
    const auto file = path(port, name ? name : "");
    if (file.empty() || file == cards[port].root)
        return sceMcResDeniedPermit;
    std::error_code error;
    if (!fs::remove(file, error))
        return error == std::errc::directory_not_empty ? sceMcResNotEmpty :
               error && error != std::errc::no_such_file_or_directory ? sceMcResDeniedPermit : sceMcResNoEntry;
    changed();
    return 0;
}

int rename(int port, int slot, const char *org, const char *newName)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (const int status = check_card(port, slot))
        return status;
    const auto from = path(port, org ? org : "");
    if (from.empty() || from == cards[port].root)
        return sceMcResDeniedPermit;
    std::error_code error;
    return fs::exists(from, error) ? rename_file(from, newName ? newName : "") : sceMcResNoEntry;
}

int get_dir(int port, int slot, const char *pattern, unsigned mode, int maxent, sceMcTblGetDir *table)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (const int status = check_card(port, slot))
        return status;
    auto &card = cards[port];
    if (mode == 0) {
        card.listing.clear();
        card.next = 0;
        const std::string_view spec = pattern ? pattern : "*";
        const auto split = spec.find_last_of("/\\");
        const auto dir = path(port, split == spec.npos ? std::string_view{} : spec.substr(0, split));
        const auto mask = fold(std::string(split == spec.npos ? spec : spec.substr(split + 1)));
        struct stat statbuf{};
        if (dir.empty() || ::stat(dir.c_str(), &statbuf) != 0 || !S_ISDIR(statbuf.st_mode))
            return sceMcResNoEntry;
        if (dir != card.root && mask == "*") {
            card.listing.push_back(entry(dir, ".", statbuf));
            card.listing.push_back(entry(dir, "..", statbuf));
        }
        const auto first = card.listing.size();
        std::error_code error;
        for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
            const auto name = it->path().filename().string();
            if (fnmatch(mask.c_str(), fold(name).c_str(), FNM_NOESCAPE) != 0 ||
                ::lstat(it->path().c_str(), &statbuf) != 0 || !(S_ISDIR(statbuf.st_mode) || S_ISREG(statbuf.st_mode)))
                continue;
            card.listing.push_back(entry(it->path(), name, statbuf));
        }
        if (error)
            return sceMcResDeniedPermit;
        std::sort(card.listing.begin() + first, card.listing.end(), [](const auto &a, const auto &b) {
            return std::memcmp(a.EntryName, b.EntryName, sizeof(a.EntryName)) < 0;
        });
    }
    int n = 0;
    while (n < maxent && card.next < card.listing.size())
        table[n++] = card.listing[card.next++];
    return n;
}

int set_file_info(int port, int slot, const char *name, const char *info, unsigned valid)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (const int status = check_card(port, slot))
        return status;
    const auto file = path(port, name ? name : "");
    std::error_code error;
    if (file.empty() || file == cards[port].root || !fs::exists(file, error))
        return sceMcResNoEntry;
    sceMcTblGetDir metadata;
    std::memcpy(&metadata, info, sizeof(metadata));
    if ((valid & sceMcFileInfoCreate) && setxattr(file.c_str(), kCreate, &metadata._Create, sizeof(metadata._Create), 0))
        return sceMcResDeniedPermit;
    if ((valid & sceMcFileInfoAttr) && setxattr(file.c_str(), kAttr, &metadata.AttrFile, sizeof(metadata.AttrFile), 0))
        return sceMcResDeniedPermit;
    if (valid & sceMcFileInfoModify) {
        const timespec times[] = {{0, UTIME_OMIT}, {time_from(metadata._Modify), 0}};
        if (::utimensat(AT_FDCWD, file.c_str(), times, AT_SYMLINK_NOFOLLOW) != 0)
            return sceMcResDeniedPermit;
    }
    const auto *entryName = reinterpret_cast<const char *>(metadata.EntryName);
    const std::string_view newName(entryName, strnlen(entryName, sizeof(metadata.EntryName)));
    if ((valid & 0x10) && !newName.empty() && file.filename() != newName)
        return rename_file(file, newName);
    changed();
    return 0;
}

int get_ent_space(int port, int slot, const char *)
{
    std::lock_guard<std::mutex> lock(mutex);
    const int status = check_card(port, slot);
    return status ? status : 0x20;
}

int format(int port, int slot)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (const int status = check_card(port, slot))
        return status;
    if (std::any_of(handles.begin(), handles.end(), [port](const Handle &h) { return h.fd >= 0 && h.port == port; }))
        return sceMcResDeniedPermit;
    auto &card = cards[port];
    std::error_code error;
    for (fs::directory_iterator it(card.root, error), end; !error && it != end; it.increment(error))
        fs::remove_all(it->path(), error);
    if (error)
        return sceMcResDeniedPermit;
    card.listing.clear();
    card.next = 0;
    changed();
    return 0;
}

int unformat(int port, int slot) { return format(port, slot); }

bool busy()
{
    std::lock_guard<std::mutex> lock(mutex);
    return (lastChange != Clock::time_point::min() && Clock::now() - lastChange < std::chrono::seconds(2)) ||
           std::any_of(handles.begin(), handles.end(), [](const Handle &h) { return h.fd >= 0 && h.writer; });
}

} // namespace memcard
