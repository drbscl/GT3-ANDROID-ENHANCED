#pragma once

#include <stdint.h>

#if UINTPTR_MAX > UINT32_MAX
struct Tex1Image;

namespace gt2k_menu {
// Both allocations come from the menu heap. Native records borrow the
// inflated bytes until release; neither block is published on failure.
Tex1Image *inflate_menu_tex1(const void *gz, uint32_t size, void **inflated);
void release_menu_tex1(Tex1Image *image, void *inflated);
}
#endif
