# Build the original game, leaving platform adapters and the launcher separate.
cmake_path(SET gt3_src NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/../../src")
include(${gt3_src}/engine/sources.cmake)
list(TRANSFORM GT3_ENGINE_SOURCES PREPEND "${gt3_src}/")
file(GLOB_RECURSE gt3_game_sources CONFIGURE_DEPENDS ${gt3_src}/game/*.cpp)
set(gt3_components
    gt3_android_kernel gt3_android_language gt3_android_settings gt3_android_pad
    gt3_android_pgl gt3_android_heap gt3_android_format gt3_android_audio
    gt3_android_memcard gt3_android_worker gt3_android_volume gt3_android_fonts
    gt3_android_model_assets gt3_android_menu_assets gt3_android_sound_archives
    gt3_android_media gt3_android_render_context gt3_android_movie
    gt3_android_iop_boot gt3_android_course_catalog)

# Component targets already own these sources. Avoid compiling a second copy,
# especially for game TUs with registration constructors.
set(gt3_shared_sources ${GT3_ENGINE_SOURCES} ${gt3_game_sources})
# Android mounts retail disc files directly; desktop's editable SQLite
# overlays use the installed data directory and Windows file sharing.
list(REMOVE_ITEM gt3_shared_sources
    ${gt3_src}/game/app/pc_param_db.cpp
    ${gt3_src}/game/app/pc_product_config.cpp
    ${gt3_src}/game/app/pc_still.cpp)
foreach(component IN LISTS gt3_components)
    get_target_property(component_sources ${component} SOURCES)
    foreach(source IN LISTS component_sources)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} NORMALIZE)
        list(REMOVE_ITEM gt3_shared_sources "${source}")
    endforeach()
endforeach()

add_library(gt3_android_game STATIC EXCLUDE_FROM_ALL
    ${gt3_shared_sources}
    ${gt3_src}/main/static_inits.cpp
    ${gt3_src}/platform/param_schema.cpp
    ${gt3_src}/platform/osd.cpp
    ${gt3_src}/platform/song_osd.cpp
    ${gt3_src}/platform/challenge_osd.cpp
    ${gt3_src}/platform/cockpit_osd.cpp
    device_input.cpp game_overlays.cpp)
target_compile_features(gt3_android_game PRIVATE cxx_std_17)
target_compile_definitions(gt3_android_game PRIVATE GT3_PC=1)
target_compile_options(gt3_android_game PRIVATE -include ${gt3_src}/../include/pc_prelude.h -ffunction-sections -fdata-sections)
target_include_directories(gt3_android_game PUBLIC ${gt3_src} ${gt3_src}/../include)
target_include_directories(gt3_android_game PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gt3_android_game PUBLIC ${gt3_components})
