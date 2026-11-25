#pragma once

#include <stddef.h>

struct FontSet;

// On success the native records own the archive through release; the texels,
// glyph names and kerning profiles remain in the original allocation.
FontSet *bitmap_font_decode(void *bytes, size_t length, void *(*alloc)(size_t));
void bitmap_font_release(FontSet *file, void (*free_block)(void *));
