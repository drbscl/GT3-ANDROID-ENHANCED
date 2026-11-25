cmake_minimum_required(VERSION 3.25)
project(gt3_android_native LANGUAGES CXX)

# This target contains the disc backend, not the Windows game executable.
add_library(gt3_android_disc STATIC
    ../../src/platform/disc_image.cpp
    ../../src/launcher/iso9660.cpp
    ../../src/launcher/volume.cpp
    ../../src/launcher/inflate.cpp
)
target_compile_features(gt3_android_disc PUBLIC cxx_std_17)
target_include_directories(gt3_android_disc PUBLIC ../../src)
# NDK armv7 needs the large-file variants of stat and pread.
target_compile_definitions(gt3_android_disc PRIVATE _FILE_OFFSET_BITS=64)
if(ANDROID)
    target_sources(gt3_android_disc PRIVATE host_disc.cpp)
    target_link_libraries(gt3_android_disc PRIVATE log)

    add_library(gt3_android_kernel STATIC
        ../../src/platform/scheduler.cpp
        ../../src/platform/ee_kernel.cpp
        log.cpp
    )
    target_compile_features(gt3_android_kernel PUBLIC cxx_std_17)
    target_include_directories(gt3_android_kernel
        PUBLIC ../../include ../../src
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_link_libraries(gt3_android_kernel PRIVATE log)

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

    option(GT3_ANDROID_TEST_KERNEL "Build the existing EE scheduler test for adb shell" OFF)
    if(GT3_ANDROID_TEST_KERNEL)
        add_executable(schedtest ../../tools/schedtest/main.cpp)
        target_link_libraries(schedtest PRIVATE gt3_android_kernel)
    endif()
endif()
