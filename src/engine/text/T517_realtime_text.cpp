/* T517 - GT2KRealTimeText: the texts that change with the language at run
 * time.  Every table (a static GT2KRealTimeText subclass per message group,
 * e.g. GT2KMSGGTMODE::Message) links itself into g_realtimeTables;
 * text/realtime.dat holds a sorted index of "<table>_<key>" names and one
 * block of texts per language.  realtime_set_language points each table's
 * texts[] into the block of a language (empty texts keep the built-in
 * default). */
#include "engine/text/realtime_file.h"
#include "engine/io/T503_vol_thread.h"
#include "game/data/T516_country.h"
#include "engine/text/T517_realtime_text.h"
#include "game/app/pc_param_db.h"                   /* PC: pc_realtime_db_file (text/realtime.sqlite3) */
#include "libc.h"
#include "platform/log.h"

#include <stdio.h>

namespace {
RealtimeFile g_realtimeData;
GT2KRealTimeText *g_realtimeTables;
}

// FUNC 0x00245588 realtime_load
//   Once: open the offset-based text archive and apply the current language.
void realtime_load(void)
{
    if (g_realtimeData.loaded())
        return;
    constexpr const char *path = "text/realtime.dat";
    size_t size = 0;
    void *data = nullptr;
#ifdef _WIN32
    data = pc_realtime_db_file(&size);
#endif
    if (!data) {
        const int bytes = file_read_payload_size(path, 1);
        if (bytes > 0) {
            size = static_cast<size_t>(bytes);
            data = file_read_blocking(path, nullptr, 0, 1, &vol_device_object);
        }
    }
    if (!g_realtimeData.open(data, size))
        pclog::fatal("Could not read %s (invalid MLTX archive)", path);
    // Translated strings borrow from the game's heap allocation for this run.
    realtime_set_language(g_00352FD8.value);
}

// FUNC 0x00245628 realtime_set_language
//   Apply nonempty translations from the selected language block.
void realtime_set_language(int lang)
{
    char key[0x400];
    for (auto *table = g_realtimeTables; table; table = table->next) {
        for (int i = 0; i < table->count; ++i) {
            const int length = snprintf(key, sizeof(key), "%s_%s", table->name, table->keys[i]);
            if (length < 0 || static_cast<size_t>(length) >= sizeof(key))
                continue;
            const char *translation = g_realtimeData.lookup(key, static_cast<size_t>(lang));
            if (translation && *translation)
                table->texts[i] = translation;
        }
    }
}

// FUNC 0x00245728 GT2KRealTimeText::GT2KRealTimeText
//   Pushes the table on the front of g_realtimeTables.  texts[] holds the
//   defaults until a language is applied.
GT2KRealTimeText::GT2KRealTimeText(const char *tableName, const char **tableKeys,
                                   const char **tableTexts, int n)
{
    name = tableName;
    next = g_realtimeTables;
    keys = tableKeys;
    texts = tableTexts;
    count = n;
    g_realtimeTables = this;
}

// FUNC 0x00245758 GT2KRealTimeText::~GT2KRealTimeText
//   Only the vptr store: the table stays linked in g_realtimeTables (as in
//   the binary).  egcs's deleting form calls operator delete when
//   (flags & 1).
GT2KRealTimeText::~GT2KRealTimeText()
{
    /* implicit: operator delete (compiler-generated: bases, members, deleting form) */
}

