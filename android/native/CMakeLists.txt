cmake_minimum_required(VERSION 3.25)
project(gt3_android_disc LANGUAGES CXX)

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
    target_link_libraries(gt3_android_disc PRIVATE log)
endif()
