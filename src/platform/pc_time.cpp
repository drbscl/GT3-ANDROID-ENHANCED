/* pc_time.cpp - the clock as the game saw it on the PS2 (pc_time.h). */
#include "platform/pc_time.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#if defined(__ANDROID__) && !defined(__LP64__)
#include <time64.h>
#endif
#endif

namespace pctime {
namespace {

constexpr int64_t kJstOffset = 9 * 3600;

int bcd(uint8_t v) { return (v >> 4) * 10 + (v & 15); }
uint8_t to_bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

#ifdef _WIN32
/* Seconds between 1601-01-01 (FILETIME) and 2000-01-01, both UTC. */
constexpr int64_t kEpoch2000 = 12591158400LL;

int64_t utc_now_seconds_since_2000()
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    int64_t t = ((int64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return t / 10000000 - kEpoch2000;
}

/* BCD clock <-> seconds since 2000 in the clock's own zone. */
int64_t bcd_to_seconds(const uint8_t *c)
{
    SYSTEMTIME st = {};
    st.wYear = (WORD)(2000 + bcd(c[7]));
    st.wMonth = (WORD)bcd(c[6]);
    st.wDay = (WORD)bcd(c[5]);
    st.wHour = (WORD)bcd(c[3]);
    st.wMinute = (WORD)bcd(c[2]);
    st.wSecond = (WORD)bcd(c[1]);
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft))
        return 0;
    int64_t t = ((int64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return t / 10000000 - kEpoch2000;
}

void seconds_to_bcd(int64_t s, uint8_t *c)
{
    int64_t t = (s + kEpoch2000) * 10000000;
    FILETIME ft;
    ft.dwLowDateTime = (DWORD)t;
    ft.dwHighDateTime = (DWORD)(t >> 32);
    SYSTEMTIME st;
    FileTimeToSystemTime(&ft, &st);
    c[1] = to_bcd(st.wSecond);
    c[2] = to_bcd(st.wMinute);
    c[3] = to_bcd(st.wHour);
    c[4] = 0;
    c[5] = to_bcd(st.wDay);
    c[6] = to_bcd(st.wMonth);
    c[7] = to_bcd(st.wYear % 100);
}
#else
constexpr int64_t kEpoch2000 = 946684800; // Unix seconds

#if defined(__ANDROID__) && !defined(__LP64__)
using Time = time64_t;
using ::gmtime64_r;
using ::localtime64_r;
using ::timegm64;
#else
using Time = time_t;
constexpr auto gmtime64_r = gmtime_r;
constexpr auto localtime64_r = localtime_r;
constexpr auto timegm64 = timegm;
#endif

int64_t utc_now_seconds_since_2000()
{
    return int64_t(time(nullptr)) - kEpoch2000;
}

int64_t bcd_to_seconds(const uint8_t *c)
{
    tm value{};
    value.tm_year = 100 + bcd(c[7]);
    value.tm_mon = bcd(c[6]) - 1;
    value.tm_mday = bcd(c[5]);
    value.tm_hour = bcd(c[3]);
    value.tm_min = bcd(c[2]);
    value.tm_sec = bcd(c[1]);
    tm normalized = value;
    const Time seconds = timegm64(&normalized);
    if (!gmtime64_r(&seconds, &normalized) ||
        value.tm_year != normalized.tm_year || value.tm_mon != normalized.tm_mon ||
        value.tm_mday != normalized.tm_mday || value.tm_hour != normalized.tm_hour ||
        value.tm_min != normalized.tm_min || value.tm_sec != normalized.tm_sec)
        return 0;
    return int64_t(seconds) - kEpoch2000;
}

void store_clock(const tm &t, uint8_t *c)
{
    c[1] = to_bcd(t.tm_sec);
    c[2] = to_bcd(t.tm_min);
    c[3] = to_bcd(t.tm_hour);
    c[4] = 0;
    c[5] = to_bcd(t.tm_mday);
    c[6] = to_bcd(t.tm_mon + 1);
    c[7] = to_bcd((t.tm_year + 1900) % 100);
}

void seconds_to_bcd(int64_t s, uint8_t *c)
{
    const Time seconds = static_cast<Time>(s + kEpoch2000);
    tm t{};
    if (gmtime64_r(&seconds, &t))
        store_clock(t, c);
}
#endif

} // namespace

uint32_t rtc_seconds_since_2000_jst()
{
    return (uint32_t)(utc_now_seconds_since_2000() + kJstOffset);
}

void bcd_jst_to_gmt(uint8_t *c)
{
    seconds_to_bcd(bcd_to_seconds(c) - kJstOffset, c);
}

void bcd_jst_to_local(uint8_t *c)
{
    int64_t utc = bcd_to_seconds(c) - kJstOffset;
#ifdef _WIN32
    /* UTC -> local with the PC's time zone rules (daylight saving included). */
    int64_t t = (utc + kEpoch2000) * 10000000;
    FILETIME ft, lft;
    ft.dwLowDateTime = (DWORD)t;
    ft.dwHighDateTime = (DWORD)(t >> 32);
    SYSTEMTIME st, lst;
    FileTimeToSystemTime(&ft, &st);
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &st, &lst))
        lst = st;
    SystemTimeToFileTime(&lst, &lft);
    int64_t l = ((int64_t)lft.dwHighDateTime << 32) | lft.dwLowDateTime;
    seconds_to_bcd(l / 10000000 - kEpoch2000, c);
#else
    const Time seconds = static_cast<Time>(utc + kEpoch2000);
    tm t{};
    if (localtime64_r(&seconds, &t))
        store_clock(t, c);
    else
        seconds_to_bcd(utc, c);
#endif
}

} // namespace pctime
