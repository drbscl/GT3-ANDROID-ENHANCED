#include "platform/log.h"

#include <android/log.h>
#include <android/set_abort_message.h>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace pclog {
namespace {

std::mutex lock;
FILE *file;

void write_file(const char *text, size_t size)
{
    std::lock_guard<std::mutex> guard(lock);
    if (file) {
        std::fwrite(text, 1, size, file);
        std::fflush(file);
    }
}

} // namespace

void open(const char *path)
{
    std::lock_guard<std::mutex> guard(lock);
    if (file)
        std::fclose(file);
    file = std::fopen(path, "wb");
}

void close()
{
    std::lock_guard<std::mutex> guard(lock);
    if (file)
        std::fclose(file);
    file = nullptr;
}

void raw(const char *text, int len)
{
    if (len <= 0)
        return;
    write_file(text, len);
    __android_log_print(ANDROID_LOG_INFO, "GT3", "%.*s", len, text);
}

void vwrite(const char *format, va_list args)
{
    char text[4096];
    int count = std::vsnprintf(text, sizeof(text) - 1, format, args);
    if (count < 0)
        return;
    if (count >= static_cast<int>(sizeof(text)) - 1)
        count = sizeof(text) - 2;
    if (!count || text[count - 1] != '\n')
        text[count++] = '\n';
    raw(text, count);
}

void write(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vwrite(format, args);
    va_end(args);
}

[[noreturn]] void fatal(const char *format, ...)
{
    char text[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    write("FATAL: %s", text);
    android_set_abort_message(text);
    std::abort();
}

} // namespace pclog
