cmake_minimum_required(VERSION 3.21...4.4)

project(ShotOnSE LANGUAGES CXX)

add_library(ShotOnSE
    src/ShotOnSE.cpp
    src/Mixer.cpp
)

target_compile_features(ShotOnSE PUBLIC cxx_std_20)
target_include_directories(ShotOnSE PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(ShotOnSE PUBLIC
    "-framework AudioToolbox"
    "-framework CoreFoundation"
)

option(SHOTONSE_BUILD_SAMPLES "Build ShotOnSE samples" ${PROJECT_IS_TOP_LEVEL})
if(SHOTONSE_BUILD_SAMPLES)
    add_executable(play_se samples/play_se.cpp)
    target_link_libraries(play_se PRIVATE ShotOnSE)
endif()
if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
    if(BUILD_TESTING)
        add_executable(shotonse_tests tests/mixer_tests.cpp)
        target_link_libraries(shotonse_tests PRIVATE ShotOnSE)
        add_test(NAME shotonse_mixer COMMAND shotonse_tests)
        set_tests_properties(shotonse_mixer PROPERTIES TIMEOUT 20)
    endif()
endif()
