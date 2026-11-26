#pragma once

#include <cstddef>

struct VifModel;

// Read the file's 32-bit model and part records. Native metadata is laid out
// in caller-owned storage and only borrows the original DMA packet bytes.
size_t vif_model_file_size(const void *file, size_t bytes, size_t offset);
VifModel *vif_model_file_build(void *storage, size_t capacity, void *file, size_t bytes, size_t offset);
