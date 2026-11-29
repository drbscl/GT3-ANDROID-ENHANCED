cmake_minimum_required(VERSION 3.25)
project(gt3_android_native LANGUAGES C CXX)

get_filename_component(GT3PC_ROOT ../.. ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
include(${GT3PC_ROOT}/cmake/chd.cmake)

# This target contains the disc backend, not the Windows game executable.
add_library(gt3_android_disc STATIC
    ../../src/platform/disc_image.cpp
    ../../src/launcher/iso9660.cpp
    ../../src/launcher/chd_image.cpp
    ../../src/launcher/volume.cpp
    ../../src/launcher/inflate.cpp
)
target_compile_features(gt3_android_disc PUBLIC cxx_std_17)
target_include_directories(gt3_android_disc PUBLIC ../../src)
# NDK armv7 needs the large-file variants of stat and pread.
target_compile_definitions(gt3_android_disc PRIVATE _FILE_OFFSET_BITS=64)
target_link_libraries(gt3_android_disc PRIVATE gt3_chd)
if(ANDROID)
    target_sources(gt3_android_disc PRIVATE disc.cpp host_disc.cpp)
    target_link_libraries(gt3_android_disc PRIVATE log)

    add_library(gt3_android_gs STATIC
        ../../src/engine/pgl/native/pgl_math.cpp
        ../../src/engine/pgl/native/pgl_state_gs.cpp
        ../../src/engine/pgl/native/pgl_state_prim.cpp
        ../../src/engine/pgl/native/gs_tex_decode.cpp
        ../../src/engine/pgl/native/gs_tex_format.cpp
        ../../src/engine/pgl/native/gs_tex_layout.cpp
        ../../src/engine/pgl/native/gs_tex_space.cpp
    )
    target_compile_features(gt3_android_gs PUBLIC cxx_std_17)
    # Match the PS2 VU arithmetic's separate multiply and add operations.
    target_compile_options(gt3_android_gs PRIVATE -ffp-contract=off)
    target_include_directories(gt3_android_gs PUBLIC ../../src)

    add_library(gt3_android_kernel STATIC
        ../../src/platform/scheduler.cpp
        ../../src/platform/ee_kernel.cpp
        ../../src/platform/frame_step.cpp
        ../../src/platform/pc_libc.cpp
        ../../src/platform/pc_time.cpp
        log.cpp
    )
    target_compile_features(gt3_android_kernel PUBLIC cxx_std_17)
    target_include_directories(gt3_android_kernel
        PUBLIC ../../include ../../src
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_link_libraries(gt3_android_kernel PRIVATE log)

    add_library(gt3_android_settings STATIC settings.cpp
        ../../src/platform/settings.cpp ../../src/platform/input_map.cpp ../../src/platform/ui_text.cpp)
    target_compile_features(gt3_android_settings PRIVATE cxx_std_17)
    target_include_directories(gt3_android_settings PRIVATE ../../src)
    target_link_libraries(gt3_android_settings PRIVATE gt3_android_kernel android)
    target_link_libraries(gt3_android_disc PRIVATE gt3_android_settings)

    add_library(gt3_android_language STATIC ../../src/platform/language.cpp)
    target_link_libraries(gt3_android_language PUBLIC gt3_android_disc PRIVATE gt3_android_settings gt3_android_kernel)

    add_library(gt3_android_pad STATIC pad.cpp)
    target_compile_features(gt3_android_pad PRIVATE cxx_std_17)
    target_include_directories(gt3_android_pad PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ../../src PRIVATE ../../include)

    add_library(gt3_android_vif STATIC ../../src/engine/pgl/native/vif_model.cpp)
    target_compile_features(gt3_android_vif PUBLIC cxx_std_17)
    target_include_directories(gt3_android_vif PRIVATE ../../src)

    add_library(gt3_android_gpu STATIC
        egl_context.cpp
        gles_render_target.cpp
        gles_sprite_executor.cpp
        gles_sprite_gif.cpp
        pgl_android.cpp
        ../../src/platform/frame_monitor.cpp
        gles_sprites.cpp
        gs_texture.cpp
        texture_pack_image.cpp
        texture_replacements.cpp
    )
    target_compile_features(gt3_android_gpu PUBLIC cxx_std_17)
    target_include_directories(gt3_android_gpu PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE ../../include ../../src)
    target_link_libraries(gt3_android_gpu PUBLIC gt3_android_gs PRIVATE
        gt3_android_vif gt3_android_kernel gt3_android_settings EGL GLESv3 android z)

    file(GLOB GT3_ANDROID_PGL CONFIGURE_DEPENDS ../../src/engine/pgl/pgl_*.cpp)
    add_library(gt3_android_pgl STATIC ${GT3_ANDROID_PGL})
    target_compile_definitions(gt3_android_pgl PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_pgl PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_pgl PUBLIC gt3_android_gpu PRIVATE gt3_android_kernel)

    add_library(gt3_android_heap STATIC
        ../../src/engine/pdistd/T530_allocator.cpp
        ../../src/engine/pdistd/T532_heap.cpp
        heap_arena.cpp
    )
    target_include_directories(gt3_android_heap PRIVATE ../../include ../../src)
    target_compile_features(gt3_android_heap PRIVATE cxx_std_17)
    set_source_files_properties(
        ../../src/engine/pdistd/T530_allocator.cpp
        ../../src/engine/pdistd/T532_heap.cpp
        PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h"
                   COMPILE_DEFINITIONS GT3_PC=1
    )
    target_link_libraries(gt3_android_heap PUBLIC gt3_android_kernel)

    add_library(gt3_android_format STATIC
        ../../src/engine/pdistd/T530a_printf_tables.cpp
        ../../src/engine/pdistd/T533_printf.cpp
        ../../src/engine/pdistd/T534_sprintf.cpp
        ../../src/engine/pdistd/T535_vsprintf.cpp
        ../../src/engine/pdistd/T539_print_format.cpp
        ../../src/engine/pdi/pdistd_misc.cpp
    )
    target_compile_definitions(gt3_android_format PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_format PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_format PRIVATE gt3_android_kernel)

    add_subdirectory(../../src/engine/sound/native ${CMAKE_CURRENT_BINARY_DIR}/sound_native)
    add_library(gt3_android_soundtrack STATIC soundtrack_android.cpp soundtrack_mp3.cpp)
    target_compile_features(gt3_android_soundtrack PUBLIC cxx_std_17)
    target_compile_definitions(gt3_android_soundtrack PRIVATE _FILE_OFFSET_BITS=64)
    target_include_directories(gt3_android_soundtrack PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(gt3_android_soundtrack PUBLIC gt3_sound_native PRIVATE mediandk)

    add_library(gt3_android_iop_sound STATIC
        ../../src/engine/sound/sound_driver.cpp
        ../../src/engine/sound/sound_seq.cpp
        ../../src/engine/pdi/T520_pdispu2.cpp
        ../../src/engine/pdi/T521_pdibgm.cpp
    )
    target_compile_definitions(gt3_android_iop_sound PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_iop_sound PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_iop_sound PUBLIC gt3_sound_native
        PRIVATE gt3_android_settings gt3_android_kernel gt3_android_soundtrack)

    add_library(gt3_android_audio STATIC audio.cpp)
    target_link_libraries(gt3_android_audio PUBLIC gt3_sound_native
        PRIVATE gt3_android_kernel gt3_android_settings OpenSLES)

    add_library(gt3_android_memcard STATIC memcard.cpp)
    target_link_libraries(gt3_android_memcard PRIVATE gt3_android_kernel)
    target_compile_definitions(gt3_android_memcard PRIVATE _FILE_OFFSET_BITS=64)

    add_library(gt3_android_worker STATIC
        ../../src/engine/system/thread_util.cpp
        ../../src/engine/io/file_missing.cpp
    )
    target_compile_definitions(gt3_android_worker PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_worker PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_worker PRIVATE gt3_android_format gt3_android_kernel)

    add_library(gt3_android_mc_manager STATIC
        ../../src/engine/io/T501_memorycard_manager.cpp
        ../../src/engine/io/mcard_io.cpp
    )
    target_compile_definitions(gt3_android_mc_manager PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_mc_manager PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_mc_manager PRIVATE
        gt3_android_memcard gt3_android_heap gt3_android_format gt3_android_worker)

    add_library(gt3_android_volume STATIC
        ../../src/engine/io/T500_vol_toc.cpp
        ../../src/engine/io/T502_file_resolve.cpp
        ../../src/engine/io/T503_vol_thread.cpp
        ../../src/engine/io/T504_file_queue.cpp
        ../../src/engine/io/T505_host_files.cpp
        ../../src/engine/io/T510_vol_device.cpp
        ../../src/engine/io/T511_inflate_loader.cpp
        ../../src/engine/io/T525_sector_cache.cpp
        ../../src/engine/io/T526_iso9660.cpp
        ../../src/engine/io/hostfs_io.cpp
        ../../src/engine/pdi/T519_pdicdvd.cpp
        ../../src/engine/pdi/T523_pdipipe.cpp
        ../../src/engine/pdistd/T536_bit_stream_buffer.cpp
        ../../src/engine/pdistd/T537_gzip_inflate.cpp
        ../../src/engine/system/scf_lock.cpp
    )
    target_compile_definitions(gt3_android_volume PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_volume PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_volume PRIVATE gt3_android_disc gt3_android_mc_manager
        gt3_android_worker gt3_android_heap gt3_android_format gt3_android_iop_sound)

    add_library(gt3_android_fonts STATIC
        ../../src/engine/text/kanji_file.cpp
        ../../src/engine/text/bitmap_font_file.cpp
        ../../src/engine/pgl/tex1_file.cpp
        ../../src/engine/pgl/native/gs_tex1.cpp
    )
    target_link_libraries(gt3_android_fonts PUBLIC gt3_android_gs PRIVATE gt3_android_kernel)

    add_library(gt3_android_model_assets STATIC
        ../../src/game/course/T453_vision_list.cpp
        ../../src/engine/gfx/model_set_file.cpp
        ../../src/engine/gfx/T452_model_anim.cpp
        ../../src/game/car/model/T455_car_model_info.cpp
        ../../src/engine/pgl/vif_model_file.cpp
    )
    target_compile_features(gt3_android_model_assets PUBLIC cxx_std_17)
    target_include_directories(gt3_android_model_assets PUBLIC ../../include ../../src)
    target_link_libraries(gt3_android_model_assets PUBLIC gt3_android_vif PRIVATE gt3_android_fonts)
    set_source_files_properties(
        ../../src/game/car/model/T455_car_model_info.cpp ../../src/game/course/T453_vision_list.cpp
        ../../src/engine/gfx/model_set_file.cpp ../../src/engine/gfx/T452_model_anim.cpp
        PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h"
                   COMPILE_DEFINITIONS GT3_PC=1)

    add_library(gt3_android_menu_assets STATIC
        ../../src/game/common/T494_text_utils.cpp
        ../../src/engine/io/T506_image_pack.cpp
        ../../src/game/menu/framework/T204_menu_heap.cpp
        ../../src/game/menu/framework/T213_menu_item.cpp
        ../../src/game/menu/framework/T225_menu_item_array.cpp
        ../../src/game/menu/framework/T229_page_layout.cpp
        ../../src/game/menu/framework/T241_link_manager.cpp
        ../../src/game/menu/framework/T242_link_relocate.cpp
        ../../src/game/menu/framework/T243_pmb_relocate.cpp
        ../../src/game/menu/framework/T257_menu_image.cpp
        ../../src/game/menu/framework/menu_link_decode.cpp
        ../../src/game/menu/framework/menu_texture_inflate.cpp)
    target_compile_definitions(gt3_android_menu_assets PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_menu_assets PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_menu_assets PRIVATE
        gt3_android_fonts gt3_android_pgl gt3_android_volume gt3_android_heap)

    add_library(gt3_android_sound_archives STATIC ../../src/game/sound/sound_archive.cpp)
    target_compile_definitions(gt3_android_sound_archives PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_sound_archives PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_sound_archives PRIVATE gt3_android_volume gt3_android_kernel)

    include(../../src/engine/media/native/sources.cmake)
    add_library(gt3_android_media STATIC ${GT3_MEDIA_NATIVE_SOURCES}
        ../../src/engine/media/native/media_services.cpp
        ../../src/engine/media/native/mpg_service.cpp)
    target_compile_features(gt3_android_media PRIVATE cxx_std_17)
    target_link_libraries(gt3_android_media PRIVATE gt3_android_disc gt3_android_kernel gt3_sound_native)

    add_library(gt3_android_render_context STATIC
        ../../src/engine/gfx/T512_render_context.cpp
        ../../src/engine/gfx/T513_vram_allocator.cpp
        ../../src/engine/gfx/T514_gs_buffer.cpp)
    target_compile_definitions(gt3_android_render_context PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_render_context PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_render_context PRIVATE
        gt3_android_pgl gt3_android_heap gt3_android_format gt3_android_worker)

    add_library(gt3_android_movie STATIC
        ../../src/engine/media/T529_mpegif.cpp
        ../../src/engine/media/mpeg_player_pc.cpp
        ../../src/engine/pdi/T522_pdimpeg.cpp
        ../../src/game/menu/framework/T253_menu_bg_movie.cpp)
    target_compile_definitions(gt3_android_movie PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_movie PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_movie PRIVATE
        gt3_android_media gt3_android_volume gt3_android_kernel gt3_android_render_context)

    add_library(gt3_android_iop_boot STATIC
        ../../src/game/app/T008_build_switches.cpp
        ../../src/game/app/T009_race_iop_load_modules.cpp
        ../../src/engine/input/usb_pc.cpp
        ../../src/engine/pdi/pdi1394_rpc.cpp
        ../../src/engine/pdi/T524_iop_load_module_base.cpp
    )
    target_compile_definitions(gt3_android_iop_boot PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_iop_boot PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_iop_boot PRIVATE
        gt3_android_volume gt3_android_iop_sound gt3_android_movie gt3_android_format gt3_android_kernel)

    add_library(gt3_android_course_catalog STATIC ../../src/game/course/course_catalog.cpp)
    target_compile_definitions(gt3_android_course_catalog PRIVATE GT3_PC=1)
    target_compile_options(gt3_android_course_catalog PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/../../include/pc_prelude.h)
    target_link_libraries(gt3_android_course_catalog PRIVATE gt3_android_volume gt3_android_format gt3_android_heap)

    include(game_sources.cmake)

    option(GT3_ANDROID_TEST_KERNEL "Build the existing EE scheduler test for adb shell" OFF)
    if(GT3_ANDROID_TEST_KERNEL)
        add_executable(schedtest ../../tools/schedtest/main.cpp)
        target_link_libraries(schedtest PRIVATE gt3_android_kernel)
    endif()

    option(GT3_ANDROID_TEST_GLES "Build the GLES pixel regression fixture for adb shell" OFF)
    if(GT3_ANDROID_TEST_GLES)
        add_executable(gles_pixel_test ../../tools/android_gles_test/main.cpp)
        target_link_libraries(gles_pixel_test PRIVATE gt3_android_gpu EGL GLESv3)
    endif()
endif()
