cmake_minimum_required(VERSION 3.25)
project(gt3_android_launcher LANGUAGES CXX)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_subdirectory(../../../../native gt3_disc)
add_library(gt3_android_launcher SHARED launcher_jni.cpp)
target_link_libraries(gt3_android_launcher PRIVATE gt3_android_language)
