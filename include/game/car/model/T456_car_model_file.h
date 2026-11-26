/* T456_car_model_file.h - the loaded car model file (translation unit T456,
 * unit u102).
 *
 * The plan put CarModelFile in T061_car_get_control.h (u021 defined it most
 * fully); this unit relocates it.
 */
#ifndef GAME_T456_CAR_MODEL_FILE_H
#define GAME_T456_CAR_MODEL_FILE_H

#include "game/game.h"

struct CarModelInfo;                            /* T455 (pointers only) */
struct ModelSet;                                /* T451 (a class there) */
struct TireFile2;                               /* T447 */
struct WheelFile2;                              /* T447 */

/* A car file's native view. On a 32-bit host it is relocated in place;
 * on a wider host the metadata borrows its tables and payloads from the
 * original file buffer. */
typedef struct CarModelFile {
    struct CarModelFile *base;                  /* 0x00 the address the offsets are relative to */
    struct CarModelInfo *info;                  /* 0x04 (T455) */
    struct ModelSet     *body;                  /* 0x08 the body model (T451); +0x2C its texture set */
    struct TireFile2    *tire;                  /* 0x0C the tyre file (T447) */
    struct WheelFile2   *wheel;                 /* 0x10 the wheel file (T447) */
    void                *unk_14;                /* 0x14 an offset, relocated with the others */
#if UINTPTR_MAX > UINT32_MAX
    void                *workArea;
#endif
} CarModelFile;

/* Decode a bounded file, keeping bytes alive until the native view is released.
 * Release only the view, not the caller's file buffer. */
CarModelFile *carmodelfile_decode(void *bytes, size_t size);
void          carmodelfile_release(CarModelFile *file);

/* The original wheel file contained in unrelocated car bytes. */
const void *carmodelfile_wheel_part(const void *bytes, size_t size, u32 *wheelSize);

/* Start of the aligned scratch space after the file bytes. */
void *carmodelfile_work_area(struct CarModelFile *f);           /* 0x00227358 */

#endif /* GAME_T456_CAR_MODEL_FILE_H */
