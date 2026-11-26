/* T179_course_data.cpp - CourseData, the loaded course file (T179), u059.
 *
 * A course is one file of the volume (courses/<region>/<name>) read into a
 * 13 MB unit of the course arena (course_read).  Its header is a table of
 * offsets that course_data_relocate turns into pointers (word 0 holds the address the
 * offsets were made for), relocating every sub-block with its own function.
 * The draw helpers pick the visible parts of the models from the vision
 * list point nearest to the camera.  The table of courses (code -> file
 * name) is built once from the "courses/US" directory of the volume and
 * sorted by code for a binary search.
 *
 * Data (retail): .data 0x002C2AF0 (the region folders, then the frame
 * info), .sdata 0x00352230..0x00352242 (the course table's three words,
 * course_path's "/"), .lit4 0x0034FF44; .rodata 0x00330A98..0x00330B38:
 * <new>'s "bad_alloc", the region folders' literals, "courses/.list", then
 * the type names "14RaceCameraBase", "11RaceMiniMap", "t9UnitArena1Ui64"
 * (UnitArena<64> instantiated first, then RaceMiniMap, then RaceCameraBase
 * defined; none of the other race display classes).
 */
// DATA_START 0x00330A98
#define GAME_T153_EMITS_TYPEINFO            /* UnitArena<64>'s type name (T153 suppresses it by default) */
#include "types.h"
#include <new>                              /* "bad_alloc" (retail's first .rodata string) */
#include "libc.h"                           /* printf */
#include "game/race/core/T153_race_course.h"          /* UnitArena<64> (no use) */
#include "game/race/display/T164_race_minimap.h"         /* RaceMiniMap (no use: the mini map record's class) */
#include "game/camera/T383_camera_manager.h"       /* CameraManager (course_draw): RaceCameraBase */
#include "game/course/T179_course_data.h"          /* this translation unit */
#include "game/course/T178_course_env.h"           /* CourseEnv, F_001A80E0, course_fog_apply */
#include "engine/gfx/T451_model_set.h"            /* ModelSet, modelset_* */
#include "game/course/T453_vision_list.h"          /* VisionList, VisionPoint, vision_relocate / nearest */
#include "engine/gfx/T454_sprite_model.h"         /* SpriteModel, spriteset_* */
#include "game/course/T457_runway.h"               /* runway_relocate */
#include "game/sound/T458_course_sound.h"         /* course_sound_relocate / locate */
#include "game/car/physics/T167_rigid_body.h"           /* GadgetShape, g_002C04B8 */
#include "game/camera/T172_course_camera.h"        /* CourseCamera::relocate */
#include "game/race/core/T131_race_ps2_render.h"      /* Matrix44 */
#include "engine/pgl/G001_flare.h"                /* gfx_*, gs_*, pgl_*, vu0_*, tex1_relocate, PGL_* */
#include "game/race/display/race_display_draw_internal.h"  /* FlareSourceData */
#include "game/race/display/race_meters_internal.h"        /* RaceMiniMapData */
#include "game/app/pc_frame.h"              /* PC: pc_anim_stepped (the dynamic frame rate) */
#include "game/app/pc_detail.h"             /* PC: the render distance (course_draw) */
#include "game/app/pc_course_scale.h"       /* PC: the course scale's draws */
#include "game/course/course_file.h"
#if UINTPTR_MAX > UINT32_MAX
#include "engine/pgl/native/pgl_bridge.h"  /* Renderer notification for native model packets. */
#endif

void course_draw_parts(CourseData *cd, const u16 *parts, int flags);
void course_reset_anims(CourseData *cd);
void course_release_clut_anims(CourseData *cd, int id);

#if UINTPTR_MAX == UINT32_MAX
/* p moved by delta bytes. */
template <class T> static inline T *reloc(T *p, int delta)
{
    return (T *)((u8 *)p + delta);
}
#endif

/* F_001A9240's scale of model58 (and of its fog). */
#define COURSE_SKY_SCALE        0.01f
/* course_draw's flags: bit 0 draws model78 (the SpriteModel) too. */
#define COURSE_DRAW_SPRITES     0x1

#if UINTPTR_MAX == UINT32_MAX
/* *p moved by delta bytes. */
template <class T> static inline void reloc_at(T **p, int delta)
{
    *p = (T *)((u8 *)*p + delta);
}

/* One relocation step of course_data_relocate: a statement macro (retail
 * has the loop notes' barriers between the steps: the header word is stored
 * before the first test, and the first step's end label is aligned; the
 * later plain `if's have no aligned labels). */
#define COURSE_RELOC(field, call)                                            \
    do {                                                                     \
        if (cd->field != 0) {                                                \
            cd->field = reloc(cd->field, delta);                             \
            call;                                                            \
        }                                                                    \
    } while (0)

// FUNC 0x001A8D18 course_data_relocate
//   Relocates a loaded course (RaceCourse::load, after course_read).
//   The gadget table is relocated in a do / while (0) block with a break
//   (its loop-depth weight gives the table s1 and delta s2, and its exit
//   label is not aligned, as retail's); the shapes through reloc_at (the
//   slot's address computed afresh, as retail's n * 4 + table + 4).
void course_data_relocate(CourseData *cd)
{
    u32 builtAt = cd->base;
    cd->base = (u32)cd;
    int delta = (int)((u32)cd - builtAt);

    COURSE_RELOC(model04, modelset_relocate(cd->model04));
    COURSE_RELOC(visionList, vision_relocate(cd->visionList));
    COURSE_RELOC(visionMirror, vision_relocate(cd->visionMirror));
    COURSE_RELOC(visionSub, vision_relocate(cd->visionSub));
    COURSE_RELOC(visionMirrorAlt, vision_relocate(cd->visionMirrorAlt));
    COURSE_RELOC(envModel, modelset_relocate(cd->envModel));
    COURSE_RELOC(envVision, vision_relocate(cd->envVision));
    COURSE_RELOC(model24, modelset_relocate(cd->model24));
    COURSE_RELOC(vis28, vision_relocate(cd->vis28));
    COURSE_RELOC(model34, modelset_relocate(cd->model34));
    COURSE_RELOC(vis38, vision_relocate(cd->vis38));
    COURSE_RELOC(model54, modelset_relocate(cd->model54));
    COURSE_RELOC(model58, modelset_relocate(cd->model58));
    COURSE_RELOC(envSky, modelset_relocate(cd->envSky));
    COURSE_RELOC(model60, modelset_relocate(cd->model60));
    COURSE_RELOC(model6C, modelset_relocate(cd->model6C));
    COURSE_RELOC(runway, runway_relocate(cd->runway));
    COURSE_RELOC(flares, cd->flares->relocate());
    COURSE_RELOC(model78, spriteset_relocate(cd->model78));
    cd->enemyLine = reloc(cd->enemyLine, delta);    /* QUIRK: not null-checked */
    COURSE_RELOC(env, F_001A80E0(cd->env));
    COURSE_RELOC(miniMap, cd->miniMap->relocate());
    COURSE_RELOC(replay, cd->replay->relocate());
    COURSE_RELOC(sound, course_sound_relocate(cd->sound));

    /* The gadget shapes: offsets relative to the table's own word 0; each
     * shape's model is an offset from the shape.  The first shape is
     * copied to g_002C04B8 (T167's template). */
    do {
        if (cd->objs == 0)
            break;
        cd->objs = reloc(cd->objs, delta);
        CourseObjTable *table = cd->objs;
        int n = 0;
        u32 end = (u32)table->obj[0];       /* the first offset: the end of the table */
        int shapeDelta = (int)((u32)table - table->base);
        for (; (u32)&table->obj[n] - (u32)table < end; n++) {
            if (table->obj[n] != 0) {
                reloc_at(&table->obj[n], shapeDelta);
                GadgetShape *shape = table->obj[n];
                reloc_at(&shape->model, (int)(u32)shape);
                modelset_relocate(shape->model);
                /* PC: a transplanted course's shape past GadgetShape::points[8]
                 * (Gadget's contact[8], its step's stack) is cut to 8, logged */
                if (shape->count > 8) {
                    printf("PC: course gadget shape %d: %d contact points, 8 kept\n", n, shape->count);
                    shape->count = 8;
                }
            }
        }
        if (n > 0)
            g_002C04B8 = *table->obj[0];
    } while (0);

    if (cd->driveParam[0] != 0)
        cd->driveParam[0] = reloc(cd->driveParam[0], delta);
    if (cd->driveParam[1] != 0)
        cd->driveParam[1] = reloc(cd->driveParam[1], delta);
    if (cd->driveParam[2] != 0)
        cd->driveParam[2] = reloc(cd->driveParam[2], delta);
    if (cd->driveParam[3] != 0)
        cd->driveParam[3] = reloc(cd->driveParam[3], delta);
    if (cd->smokeTex != 0) {
        cd->smokeTex = reloc(cd->smokeTex, delta);
        tex1_relocate(cd->smokeTex);
    }
    if (cd->unk_64 != 0)
        cd->unk_64 = reloc((u8 *)cd->unk_64, delta);
}
#else
CourseData *course_data_relocate(void *file, size_t bytes, const char *&error)
{
    CourseData *cd = course_data_from_file(file, bytes, error);
    if (!cd)
        return nullptr;
    ModelSet *const models[] = {cd->model04, cd->envModel, cd->model24, cd->model34,
                               cd->model54, cd->model58, cd->envSky, cd->model60, cd->model6C};
    for (size_t i = 0; i < sizeof(models) / sizeof(models[0]); ++i) {
        ModelSet *m = models[i];
        if (!m || !m->packets)
            continue;
        size_t first = 0;
        while (models[first] != m)
            ++first;
        if (first == i)
            pglr_modelset_loaded(reinterpret_cast<const void *const *>(m->packets), m->nPackets);
    }
    if (cd->model78) {
        for (u16 i = 0; i < cd->model78->nPackets; ++i)
            if (auto *p = cd->model78->packets[i])
                pglr_model_loaded(p);
    }
    if (cd->objs) {
        g_002C04B8 = *cd->objs->obj[0];
        for (u32 i = 0; i < cd->objs->count; ++i) {
            if (const GadgetShape *shape = cd->objs->obj[i]) {
                ModelSet *m = shape->model;
                if (m->packets)
                    pglr_modelset_loaded(reinterpret_cast<const void *const *>(m->packets), m->nPackets);
            }
        }
    }
    return cd;
}
#endif

// FUNC 0x001A9178 F_001A9178
//   RaceCourse::unload. The serialized file remains in the course arena.
void F_001A9178(CourseData *cd)
{
#if UINTPTR_MAX > UINT32_MAX
    free(cd);
#endif
}

// FUNC 0x001A9180 F_001A9180
//   RacePS2Base::virtual_8: the animations reset, then course_sound_locate
//   (the course sound's lap sections on the runway).
void F_001A9180(CourseData *cd)
{
    course_reset_anims(cd);
    if (cd->sound != 0)
        course_sound_locate(cd->sound, cd->runway);
}

// FUNC 0x001A91B8 course_draw_model54
//   Unreferenced: course_draw_model with model54.
void course_draw_model54(CourseData *cd)
{
    course_draw_model(cd, cd->model54);
}

// FUNC 0x001A91D8 course_draw_model
//   Draws a whole model with the fog range (0, 1) (`cd' is unused); the fog
//   pushed and popped (PGL_ATTR_FOG), the translation of the pushed matrix
//   reset (vu0_reset_translation: drawn around the eye).
void course_draw_model(CourseData *cd, ModelSet *model)
{
    if (model != 0) {
        pgl_push_attrib(PGL_ATTR_FOG);
        gfx_set_fog_params(0.0f, 1.0f);
        pgl_push_matrix();
        vu0_reset_translation();
        /* PC (2026-11-11, user: the course scale "doesn't scale certain model
         * sets correctly ... the course's background"): the course scale
         * about the eye (game/app/pc_course_scale.h): the scenery at a
         * distance seen where the stretched course would put it - nothing
         * changes with the same scale on every axis; stretched or mirrored
         * along one, it is too.  (The fog start 0: the same fog at any depth) */
        pc_course_draw_begin(cd);
        modelset_draw_all(model);
        pc_course_draw_end(cd);
        pgl_pop_matrix();
        pgl_pop_attrib();
    }
}

/* The course fog at a scale (an inline wrapper, as the original's: its
 * argument goes straight to $f12, so egcs does not keep 0.01 in a saved
 * register for vu0_scale; retail loads the constant twice). */
static inline void env_fog(CourseEnv *env, f32 scale)
{
    course_fog_apply(&env->fog, scale);
}

// FUNC 0x001A9240 F_001A9240
//   Draws model58 scaled by 0.01 after clearing the frame (colour 0, only
//   the alpha byte written: write mask 0xFF000000), with the course fog at
//   scale 0.01.  The matrix: the current one kept, the identity scaled,
//   then multiplied by the kept one.
void F_001A9240(CourseData *cd)
{
    Matrix44 saved;
    pgl_push_attrib(PGL_ATTR_FOG);
    env_fog(cd->env, COURSE_SKY_SCALE);     /* implicit: course_fog_apply (inline env_fog) */
    gfx_set_frame_write_mask(0xFF000000);
    gs_set_clear_color(0);
    gs_clear_buffers(PGL_CLEAR_COLOR | PGL_CLEAR_DEPTH);
    gfx_set_frame_write_mask(0xFFFFFFFF);
    pgl_push_matrix();
    pgl_get_matrix(&saved.m[0][0]);
    vu0_load_identity_regs();
    vu0_scale(COURSE_SKY_SCALE, COURSE_SKY_SCALE, COURSE_SKY_SCALE);
    pgl_mult_matrix(&saved.m[0][0]);
    /* PC (2026-11-11, user: on a scaled course "the giant building in front
     * is moving toward the camera and eventually clips into the main
     * geometry"): model58 is scenery in world places (the eye's scale 0.01
     * only fits its depth in the far clip: the picture is the same), so it
     * takes the course scale in the world as the course does
     * (game/app/pc_course_scale.h); unscaled, the stretched course passed
     * its buildings */
    pc_course_draw_begin(cd);
    modelset_draw_all(cd->model58);
    pc_course_draw_end(cd);
    pgl_pop_matrix();
    pgl_pop_attrib();
}

// FUNC 0x001A92E8 course_draw
//   Draws the course from the camera position: the parts listed by the
//   point of vision list `v' nearest to the camera (all of them when v is
//   NULL) to course_draw_parts.
void course_draw(CourseData *cd, VisionList *v, CameraManager *cm, int flags)
{
    f32 x = cm->getPositionX();
    f32 y = cm->getPositionY();
    f32 z = cm->getPositionZ();
    const u16 *parts;
    if (v == 0)
        parts = 0;
    else if (v == cd->visionList && pc_render_scale() > 1.0f)
        /* PC: the render distance (game/app/pc_detail.h): the parts of the
         * main list's points within the extra distance too */
        parts = pc_vision_parts(v, x, y, z, (pc_render_scale() - 1.0f) * cd->env->farClip);
    else
        parts = vision_nearest(v, x, y, z)->parts;
    course_draw_parts(cd, parts, flags);
}

// FUNC 0x001A93B0 course_draw_parts
//   With a part list {n, part[n]}: draws those parts of model04 (and, with
//   flags bit 0, of model78); without: all of model04 / model78 (the second
//   not NULL-tested).  Then all of model6C.
void course_draw_parts(CourseData *cd, const u16 *parts, int flags)
{
    pc_course_draw_begin(cd);               /* PC: the course scale (game/app/pc_course_scale.h) */
    if (parts != 0) {
        int n = *parts++;
        modelset_begin_draw(cd->model04);
        if (n != 0) {
            const u16 *p = parts;
            for (int k = n; k != 0; k--) {
                modelset_run_part(cd->model04, *p);
                p++;
            }
        }
        modelset_end_draw(cd->model04);
        if (cd->model78 != 0 && (flags & COURSE_DRAW_SPRITES)) {
            spriteset_begin_draw(cd->model78);
            if (n != 0) {
                const u16 *p = parts;
                for (int k = n; k != 0; k--) {
                    spriteset_draw_part(cd->model78, *p);
                    p++;
                }
            }
            spriteset_end_draw(cd->model78);
        }
    } else {
        modelset_draw_all(cd->model04);
        spriteset_draw_all(cd->model78);
    }
    if (cd->model6C != 0)
        modelset_draw_all(cd->model6C);
    pc_course_draw_end(cd);                 /* PC */
}

// FUNC 0x001A94C8 course_draw_reflection_a
//   The road reflection's model24 through vision list vis28 at x, y, z
//   (RacePS2Base::drawReflections).
void course_draw_reflection_a(CourseData *cd, f32 x, f32 y, f32 z)
{
    const u16 *parts;
    if (cd->vis28 == 0)
        parts = 0;
    else
        parts = vision_nearest(cd->vis28, x, y, z)->parts;
    pc_course_draw_begin(cd);               /* PC: the course scale (game/app/pc_course_scale.h) */
    if (parts != 0) {
        int n = *parts++;
        modelset_begin_draw(cd->model24);
        if (n != 0) {
            const u16 *p = parts;
            for (int k = n; k != 0; k--) {
                modelset_run_part(cd->model24, *p);
                p++;
            }
        }
        modelset_end_draw(cd->model24);
        pc_course_draw_end(cd);             /* PC */
        return;
    }
    modelset_draw_all(cd->model24);
    pc_course_draw_end(cd);                 /* PC */
}

// FUNC 0x001A9578 course_draw_reflection_b
//   The same with model34 / vis38 (RacePS2Base::drawReflections).
void course_draw_reflection_b(CourseData *cd, f32 x, f32 y, f32 z)
{
    const u16 *parts;
    if (cd->vis38 == 0)
        parts = 0;
    else
        parts = vision_nearest(cd->vis38, x, y, z)->parts;
    pc_course_draw_begin(cd);               /* PC: the course scale (game/app/pc_course_scale.h) */
    if (parts != 0) {
        int n = *parts++;
        modelset_begin_draw(cd->model34);
        if (n != 0) {
            const u16 *p = parts;
            for (int k = n; k != 0; k--) {
                modelset_run_part(cd->model34, *p);
                p++;
            }
        }
        modelset_end_draw(cd->model34);
        pc_course_draw_end(cd);             /* PC */
        return;
    }
    modelset_draw_all(cd->model34);
    pc_course_draw_end(cd);                 /* PC */
}


// FUNC 0x001A9628 course_submit_flares
//   Submits the flare source groups listed in {n, group[n]} (all when the
//   list is NULL) to the FlareClass (RacePS2Base::addCourseLights).
void course_submit_flares(CourseData *cd, FlareClass *fc, const u16 *groups)
{
    FlareSourceData *flares = cd->flares;
    if (groups != 0) {
        int n = *groups++;
        if (n != 0) {
            const u16 *p = groups;
            for (int k = n; k != 0; k--) {
                flares->submit(fc, *p);
                p++;
            }
        }
    } else {
        flares->submit(fc, -1);
    }
}

// FUNC 0x001A96B8 F_001A96B8
//   Called by RaceOrganization::updateStartAndTimer (the second argument is
//   ignored): steps the animations by 100, then by -v, each followed by
//   course_release_clut_anims(cd, 1).
void F_001A96B8(CourseData *cd, void *unused, f32 v)
{
    course_step_anims(cd, 1, 100.0f);
    course_release_clut_anims(cd, 1);
    course_step_anims(cd, 1, -v);
    course_release_clut_anims(cd, 1);
}

/* The enhanced engine (rendering.md 8 a): the four drivers below also tick
 * the second reflection model, model34 (course_draw_reflection_b's), as
 * Lupo 2's do (L2 0x001AB030 / 0x001AB098 / 0x001AB128 / 0x001AB178: one
 * more modelset_* call on package +0x34, after model24).  GT3's courses:
 * 41 of the 321 course files have a model34, none with CLUT records or
 * animation tracks with targets, so nothing changes for them; the reflection
 * of an animated course part (Lupo 2's hongkong has one) now moves with it. */

// FUNC 0x001A9720 course_reset_anims
//   The animated models' animations reset (modelset_reset_anims /
//   spriteset_reset_clut_anims).  modelset_reset_anims takes an animation
//   id in the enhanced engine: -1, every record (T451).
void course_reset_anims(CourseData *cd)
{
    modelset_reset_anims(cd->model04, -1);
    modelset_reset_anims(cd->model58, -1);
    modelset_reset_anims(cd->envModel, -1);
    modelset_reset_anims(cd->model24, -1);
    modelset_reset_anims(cd->model34, -1);         /* Lupo 2 (L2 0x001AB074) */
    spriteset_reset_clut_anims(cd->model78);
}

// FUNC 0x001A9768 course_step_anims
//   Per frame (RacePS2Base::virtual_28): the animated models' animations
//   stepped (animation id, time).  The callees take the time before the id
//   (T451 / T454): retail sets $f12 before $a1 for each call.
void course_step_anims(CourseData *cd, int a, f32 v)
{
    modelset_step_anims(cd->model04, v, a);
    modelset_step_anims(cd->model58, v, a);
    modelset_step_anims(cd->envModel, v, a);
    modelset_step_anims(cd->model24, v, a);
    modelset_step_anims(cd->model34, v, a);       /* Lupo 2 (L2 0x001AB0F8) */
    spriteset_step_clut_anims(cd->model78, v, a);
    if (a < 0 && v != 0.0f)                       /* PC: the tracks stepped (course_pose_anims) */
        pc_anim_stepped(cd, v);
}

/* PC (no original): the animated models' tracks posed at ofs from the
 * tick's state (modelset_pose_anims; 0: the tick's), for a race view drawn
 * between two ticks at the shown time (RacePS2Base, T131; game/app/
 * pc_frame.h).  The CLUT animations stay per tick. */
void course_pose_anims(CourseData *cd, f32 ofs)
{
    modelset_pose_anims(cd->model04, ofs);
    modelset_pose_anims(cd->model58, ofs);
    modelset_pose_anims(cd->envModel, ofs);
    modelset_pose_anims(cd->model24, ofs);
    modelset_pose_anims(cd->model34, ofs);
}

/* PC (no original): the animated models' CLUT animations written into
 * their palettes at ofs from their state (every animation, as
 * course_step_anims(-1) steps them; 0: the state's colours), at the end of
 * a race frame drawn between two ticks (T131; the palettes are read when the
 * frame's lists execute). */
void course_pose_clut_anims(CourseData *cd, f32 ofs)
{
    modelset_pose_clut_anims(cd->model04, -1, ofs);
    modelset_pose_clut_anims(cd->model58, -1, ofs);
    modelset_pose_clut_anims(cd->envModel, -1, ofs);
    modelset_pose_clut_anims(cd->model24, -1, ofs);
    modelset_pose_clut_anims(cd->model34, -1, ofs);
    spriteset_pose_clut_anims(cd->model78, -1, ofs);
}

// FUNC 0x001A97E8 course_apply_clut_anims
//   RacePS2Base::virtual_3: the animated models' CLUT animations applied.
void course_apply_clut_anims(CourseData *cd)
{
    modelset_apply_clut_anims(cd->model04);
    modelset_apply_clut_anims(cd->model58);
    modelset_apply_clut_anims(cd->envModel);
    modelset_apply_clut_anims(cd->model24);
    modelset_apply_clut_anims(cd->model34);       /* Lupo 2 (L2 0x001AB158) */
    spriteset_apply_clut_anims(cd->model78);
}

// FUNC 0x001A9830 course_release_clut_anims
void course_release_clut_anims(CourseData *cd, int id)
{
    modelset_release_clut_anims(cd->model04, id);
    modelset_release_clut_anims(cd->model58, id);
    modelset_release_clut_anims(cd->envModel, id);
    modelset_release_clut_anims(cd->model24, id);
    modelset_release_clut_anims(cd->model34, id); /* Lupo 2 (L2 0x001AB1C0) */
    spriteset_release_clut_anims(cd->model78, id);
}

/* .sdata 0x00352244: an initialised word (4) nothing in the program reads,
 * between T179's "/" and T184's pool; which of T179..T184 defined it the
 * bytes cannot tell (ref/data/u061/notes.md).  Defined here, after the last
 * function, so that the image's word comes from the C. */
int g_00352244 = 4;                         /* 0x00352244 unreferenced */
