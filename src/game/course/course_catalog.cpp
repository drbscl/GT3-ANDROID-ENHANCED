/* The course directory and file reads from T179, used by game_init before
 * the race renderer or course model relocation is needed. */
#include "game/course/T179_course_data.h"
#include "game/data/T481_car_data_base.h"
#include "engine/io/T500_vol_toc.h"
#include "engine/io/T502_file_resolve.h"
#include "engine/io/T503_vol_thread.h"
#include "engine/pdistd/T532_heap.h"
#include "game/sound/car_sound_internal.h"
#include "libc.h"
#include "runtime/newlib/G007_stdio.h"

/* ------------------------------------------------------------------------ */
/* The course table                                                         */
/* ------------------------------------------------------------------------ */

/* The TOC records (T500): a directory record's entry offsets start at
 * +0xC; a record's word 0 holds its name's offset in the low 24 bits. */
#define VOL_DIR_ENTRIES         0xC
#define VOL_NAME_MASK           0xFFFFFF
/* The table (.sdata, -G8: explicit initialisers, so written here, before
 * course_path's "/"; uninitialised globals would come after it). */
int              g_00352230 = 0;            /* 0x00352230 the number of courses */
CourseListEntry *g_00352234 = 0;            /* 0x00352234 the table, sorted by code */
int              g_00352238 = 0;            /* 0x00352238 the region (index into g_002C2AF0) */
/* The region folders (.data; their literals .rodata, written just before
 * the table, "courses/US" once: course_table_init's COURSE_DIR is the same
 * literal). */
const char *g_002C2AF0[5] = {               /* 0x002C2AF0 */
    "courses/US", "courses/JP", "courses/US", "courses/UK", "courses/EU",
};
/* Nothing references it (no code of the image loads 0x00330AE8): a list
 * file of the course folder, kept as data at its place (after the folders'
 * literals, before the type names: an extern const is written where it is
 * defined).  Its use in the original is not known. */
extern const char g_00330AE8[];
const char g_00330AE8[] = "courses/.list";  /* 0x00330AE8 */

// FUNC 0x001A9898 course_code_compare
//   The qsort comparison of CourseListEntry (unsigned 64-bit codes).
int course_code_compare(const void *a, const void *b)
{
    u64 x = *(const u64 *)a;
    u64 y = *(const u64 *)b;
    if (x < y)
        return -1;
    return y < x;
}

// FUNC 0x001A98C0 course_set_region
//   The region whose course folder course_path uses (called by
//   set_course_region, T050).
void course_set_region(int region)
{
    g_00352238 = region;
}

/* A word of a TOC image (retail adds the record offset to the image
 * last: image + (off + 4), image + (off + i * 4 + 0xC)). */
static inline u32 toc_word(const u8 *image, u32 off)
{
    return *(const u32 *)(image + off);
}

/* PC: the course folder of this run: the region's (course_set_region: the
 * run's language, set before course_table_init by game_init), else the
 * first of courses/US, JP, UK, EU the data has - the Japanese disc's
 * courses are in courses/JP alone (its volume has them in courses itself,
 * its code reads "courses/<name>"; the launcher installs them in courses/JP,
 * docs/languages.md "The installed files"); the US, PAL and bundle discs
 * have all four.  Retail listed courses/US and read the region's (user
 * report: the Japanese disc's files crashed at boot, courses/US not found:
 * the empty TOC's word 1 read at address 4).  Set by course_table_init,
 * read by course_path. */
static const char *s_pcCourseDir;
/* PC: course_read_file_of's course and the course whose file it reads */
static u64 s_pcReadCode, s_pcReadFile;

// FUNC 0x001A98C8 course_table_init
//   Builds the course table from the "courses/US" directory of the volume
//   (its record: word 1 = entries + 1, entry record offsets from word 3; an
//   entry record's low 24 bits locate its name, T500) and sorts it by code
//   (called by game_init, T007).
void course_table_init(void)
{
    VolDir dir;
    int i = 0;
    VolDevice *dev = &vol_device_object;    /* retail adds the toc offset to the
                                               address in a register */
    /* PC: the run's course folder (above; retail: COURSE_DIR) */
    const int pcOrder[5] = {g_00352238, 2, 1, 3, 4};    /* the region's, US, JP, UK, EU */
    s_pcCourseDir = NULL;
    for (int k = 0; k < 5 && s_pcCourseDir == NULL; k++) {
        const int r = pcOrder[k] >= 0 && pcOrder[k] < 5 ? pcOrder[k] : 2;
        vol_toc_lookup(&dir, &dev->toc, g_002C2AF0[r]);
        if (dir.toc->data != NULL)
            s_pcCourseDir = g_002C2AF0[r];
    }
    if (s_pcCourseDir == NULL) {
        printf("PC: courses: none of courses/US, JP, UK, EU: no courses\n");
        g_00352230 = 0;
        return;
    }
    if (strcmp(s_pcCourseDir, g_002C2AF0[g_00352238 >= 0 && g_00352238 < 5 ? g_00352238 : 2]) != 0)
        printf("PC: courses: the region's folder is not there: %s\n", s_pcCourseDir);
    u8 *image = dir.toc->data;
    int n = toc_word(image, dir.off + 4) - 1;
    g_00352230 = n;
    g_00352234 = (CourseListEntry *)realloc(g_00352234, n * sizeof(CourseListEntry));
    for (; i < g_00352230; i++) {
        VolDir entry;                       /* a dead copy on the stack (sp+0x10) */
        u8 *data = dir.toc->data;
        CourseListEntry *ent = &g_00352234[i];
        entry.toc = dir.toc;
        entry.off = toc_word(data, dir.off + i * 4 + VOL_DIR_ENTRIES);
        const char *name = (const char *)(data + (toc_word(data, entry.off) & VOL_NAME_MASK));
        ent->name = name;
        ent->code = nameToCode(name);
    }
    qsort(g_00352234, g_00352230, sizeof(CourseListEntry), course_code_compare);
}

// FUNC 0x001A99D8 course_find
//   Binary search of the course table; the index of `code', 0 when absent.
int course_find(u64 code)
{
    int lo = 0;
    int hi = g_00352230;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        CourseListEntry *e = &g_00352234[mid];
        if (code == e->code)
            return mid;
        if (code < e->code)
            hi = mid;
        else
            lo = mid + 1;
    }
    return 0;
}

// FUNC 0x001A9A30 course_file_name
//   The file name of course `code' (the first course's when absent).
const char *course_file_name(u64 code)
{
    if (code == s_pcReadCode && code != 0)  /* PC: course_read_file_of */
        code = s_pcReadFile;
    int i = course_find(code);
    return g_00352234[i].name;
}

/* PC (no original): see T179_course_data.h. */
const char *course_table_name(u64 code)
{
    if (g_00352230 <= 0)
        return NULL;
    const CourseListEntry *e = &g_00352234[course_find(code)];
    return e->code == code ? e->name : NULL;
}

/* PC (no original): see T179_course_data.h. */
int course_table_size(void)
{
    return g_00352230;
}

/* PC (no original): see T179_course_data.h. */
const char *course_table_at(int i)
{
    return g_00352234[i].name;
}

/* PC (no original): see T179_course_data.h. */
void course_read_file_of(u64 code, u64 file)
{
    s_pcReadCode = code;
    s_pcReadFile = file;
}

// FUNC 0x001A9A60 course_path
//   buf = "<region folder>/<name>"; returns buf.
char *course_path(u64 code, char *buf)
{
    strcpy(buf, s_pcCourseDir != NULL ? s_pcCourseDir : g_002C2AF0[g_00352238]);   /* PC: the run's folder (above) */
    strcat(buf, "/");
    strcat(buf, course_file_name(code));
    return buf;
}

/* PC (no original): the bytes course `code' takes unpacked, rounded up to
 * 64 (file_request's rounding); RaceCourse::load sizes the arena's unit by
 * it (a transplanted course can outgrow 0xD00000). */
u32 course_file_size(u64 code)
{
    char path[0x100];
    return (file_size_retry(course_path(code, path), 0, &vol_device_object) + 0x3F) & ~0x3Fu;
}

// FUNC 0x001A9AD8 course_read
//   Reads course `code' from the volume into `block' (at most 0xD00000
//   bytes, inflated if packed: unpack 1); called by RaceCourse::load.
//   PC: the file's own size, at most `capacity' (the block's size; was
//   COURSE_FILE_MAX: a bigger course was cut off silently and relocated past
//   its end); a cut is logged.
CourseData *course_read(u64 code, void *block, u32 capacity)
{
    char path[0x100];                       /* PC: was 0x40 (a transplanted course's long name) */
    u32 size = course_file_size(code);
    course_path(code, path);
    if (size > capacity) {
        printf("PC: course %s: %u bytes, its block %u: cut off\n", path, size, capacity);
        size = capacity;
    }
    return (CourseData *)file_read_blocking(path, block, (int)size, 1, &vol_device_object);
}

// FUNC 0x001A9B20 course_list_names
//   Unreferenced: *names = a malloc'ed array of the course names; returns
//   their number.
int course_list_names(const char ***names)
{
    const char **v = (const char **)malloc(g_00352230 * sizeof(const char *));
    for (int i = 0; i < g_00352230; i++)
        v[i] = g_00352234[i].name;
    *names = v;
    return g_00352230;
}
