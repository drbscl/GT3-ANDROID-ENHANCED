#pragma once

#include "platform/host_file.h"

// The start grid and lap length from the serialized CourseData and Runway
// records. Their pointer words remain 32-bit on every host ABI.
struct CourseFileRunway {
    int places = -1;
    float lap = 0;
};

inline CourseFileRunway read_course_file_runway(int fd)
{
    constexpr uint64_t kRunwayWord = 0x70, kLapLength = 0x18, kGridCount = 0x28;
    CourseFileRunway result;
    uint32_t base, runway;
    if (host_file_read_at(fd, 0, &base, sizeof(base)) != sizeof(base) || (base & 0xffff) == 0x8b1f ||
        host_file_read_at(fd, kRunwayWord, &runway, sizeof(runway)) != sizeof(runway))
        return result;
    if (runway == 0) {
        result.places = 0;
    } else if (runway > base) {
        const auto at = static_cast<uint64_t>(runway - base);
        uint32_t grid;
        float length;
        if (host_file_read_at(fd, at + kGridCount, &grid, sizeof(grid)) == sizeof(grid) && grid <= 64)
            result.places = static_cast<int>(grid);
        if (host_file_read_at(fd, at + kLapLength, &length, sizeof(length)) == sizeof(length) &&
            length > 1 && length < 1.0e6f)
            result.lap = length;
    }
    return result;
}
