#pragma once

#include <stddef.h>

struct KanjiFontFile;

// Builds native pointer records for a KNJI archive. Glyphs, the character
// map and palettes are borrowed from the original allocation. A successful
// result takes ownership of it; on failure it still belongs to the caller.
KanjiFontFile *kanji_file_decode(void *bytes, size_t length, void *(*alloc)(size_t));
void kanji_file_release(KanjiFontFile *file, void (*free_block)(void *));
