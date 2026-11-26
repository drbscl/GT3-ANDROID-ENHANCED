#pragma once

#include <stddef.h>
#include <stdint.h>

#if UINTPTR_MAX > UINT32_MAX
class CourseData;
class CourseCamera;

// Return one aligned allocation of native metadata (free with the game heap).
// Pointer-free arrays and payloads borrow the writable file until that free.
// On failure, error identifies the invalid section or allocation failure.
CourseData *course_data_from_file(void *file, size_t bytes, const char *&error);
CourseCamera *course_camera_from_file(void *file, size_t bytes, const char *&error);
#endif
