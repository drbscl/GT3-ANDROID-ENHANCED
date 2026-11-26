cmake_minimum_required(VERSION 3.25)
project(gt3_android_launcher LANGUAGES C CXX)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_subdirectory(../../../../native gt3_disc)
add_library(gt3_android_launcher SHARED launcher_jni.cpp launcher_profile_jni.cpp controller_settings_jni.cpp
    mod_manager_jni.cpp soundtrack_jni.cpp)
target_include_directories(gt3_android_launcher PRIVATE ../../../../native ../../../../../src)
target_compile_definitions(gt3_android_launcher PRIVATE _FILE_OFFSET_BITS=64)
target_link_libraries(gt3_android_launcher PRIVATE gt3_android_language gt3_android_settings gt3_android_soundtrack)

option(GT3_ANDROID_PACKAGE_GAME "Package the original native runtime with the launcher" OFF)
if(GT3_ANDROID_PACKAGE_GAME)
    add_library(gt3_android_game_session SHARED game_jni.cpp controller_input_jni.cpp texture_images_jni.cpp)
    target_compile_features(gt3_android_game_session PRIVATE cxx_std_17)
    target_link_options(gt3_android_game_session PRIVATE -Wl,--no-undefined,--gc-sections,--exclude-libs,ALL)
    target_link_libraries(gt3_android_game_session PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,gt3_android_game>" gt3_android_gpu gt3_android_soundtrack android jnigraphics)
endif()
