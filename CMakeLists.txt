cmake_minimum_required(VERSION 3.20)

project(ShotOnSE LANGUAGES CXX)

add_library(ShotOnSE
    src/ShotOnSE.cpp
)

target_compile_features(ShotOnSE PUBLIC cxx_std_20)
target_include_directories(ShotOnSE PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(ShotOnSE PUBLIC
    "-framework AudioToolbox"
    "-framework CoreFoundation"
)

add_executable(play_se samples/play_se.cpp)
target_link_libraries(play_se PRIVATE ShotOnSE)
