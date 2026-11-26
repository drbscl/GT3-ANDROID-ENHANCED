#pragma once

#include <stddef.h>

struct AdsInf;
struct MusicInf;
struct SeInf;
struct SeqgEntry;

// Native table; the packed archive owns the track bytecode.
struct SeqgArchive {
    void *archive;
    unsigned count;
    SeqgEntry *entries;
};

// On success the native table owns bytes, which still holds the strings
// and beat samples. The decoder does not take ownership on failure.
AdsInf *bgm_decode_ads(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *));
MusicInf *bgm_decode_music(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *));
SeInf *sound_decode_effects(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *));
SeqgArchive *sound_decode_sequences(void *bytes, size_t size, void *(*alloc)(size_t), void (*release)(void *));

// Read required boot archives through the original volume worker.
AdsInf *bgm_load_ads_archive(const char *path);
MusicInf *bgm_load_music_archive(const char *path);
SeInf *sound_load_effects_archive(const char *path);
SeqgArchive *sound_load_sequence_archive(const char *path);
