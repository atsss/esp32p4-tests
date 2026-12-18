# Host-side unit tests for voice_assistant_vision's pure-logic code (the turn state machine
# and the image message builder). Builds with the host compiler (Linux or macOS, x86_64 or
# arm64); no ESP-IDF, FreeRTOS or hardware needed. The code under test has no ESP-IDF
# dependencies, so unlike voice_timer/test there are no stubs or fakes.
cmake_minimum_required(VERSION 3.20)
project(voice_assistant_vision_tests C CXX)

set(CMAKE_POLICY_VERSION_MINIMUM 3.5)   # cJSON declares an old minimum
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_Declare(googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz)

# Same cJSON release as the espressif/cjson component used by the firmware. The tests parse
# the generated messages with it to check they are valid JSON.
set(ENABLE_CJSON_TEST OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_UTILS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(cjson
    URL https://github.com/DaveGamble/cJSON/archive/refs/tags/v1.7.18.tar.gz)

FetchContent_MakeAvailable(googletest cjson)

set(MAIN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../main)

add_executable(voice_assistant_vision_tests
    test_image_message.cpp
    test_vision_turn.cpp
    test_turn_record.cpp
    # Code under test (unmodified firmware sources)
    ${MAIN_DIR}/image_message.c
    ${MAIN_DIR}/vision_turn.c
    ${MAIN_DIR}/turn_record.c
)
target_include_directories(voice_assistant_vision_tests PRIVATE ${MAIN_DIR} ${cjson_SOURCE_DIR})
target_compile_options(voice_assistant_vision_tests PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(voice_assistant_vision_tests PRIVATE GTest::gtest_main cjson)

enable_testing()
include(GoogleTest)
gtest_discover_tests(voice_assistant_vision_tests)
