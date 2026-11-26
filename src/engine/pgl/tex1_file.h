#pragma once

#include <stddef.h>

struct Tex1Image;

// Returns the size of the native metadata (zero for an invalid file). The
// set is at offset within bytes; Tex1.self identifies its on-disk base.
size_t tex1_file_size(void *bytes, size_t length, size_t offset);

// Place native records in suitably aligned storage, borrowing texels,
// variation words and CLUT palettes from bytes for the set's lifetime.
Tex1Image *tex1_file_build(void *storage, size_t capacity, void *bytes, size_t length, size_t offset);
