# Host-side unit tests for camera_tool_call's skill layer (registry, timer skill, camera skill, turn records). Builds with the host compiler
# (Linux or macOS, x86_64 or arm64); no ESP-IDF, FreeRTOS or hardware needed.
# ESP-IDF APIs are replaced by stubs/ (headers) and fakes/ (implementations).
cmake_minimum_required(VERSION 3.20)
project(camera_tool_call_tests C CXX)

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

# Same cJSON release as the espressif/cjson component used by the firmware.
set(ENABLE_CJSON_TEST OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_UTILS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(cjson
    URL https://github.com/DaveGamble/cJSON/archive/refs/tags/v1.7.18.tar.gz)

FetchContent_MakeAvailable(googletest cjson)

set(MAIN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../main)

add_executable(camera_tool_call_tests
    test_skill.cpp
    test_look_skill.cpp
    test_timer_skill.cpp
    test_turn_record.cpp
    # Code under test (unmodified firmware sources)
    ${MAIN_DIR}/skill.c
    ${MAIN_DIR}/timer_skill.c
    ${MAIN_DIR}/look_skill.c
    ${MAIN_DIR}/turn_record.c
    # Fakes standing in for ESP-IDF / hardware-bound code
    fakes/fake_esp_timer.c
    fakes/fake_alarm.c
)
# stubs/ comes first so "esp_log.h" etc. resolve to the stubs.
target_include_directories(camera_tool_call_tests PRIVATE stubs fakes ${MAIN_DIR} ${cjson_SOURCE_DIR})
target_compile_options(camera_tool_call_tests PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(camera_tool_call_tests PRIVATE GTest::gtest_main cjson)

enable_testing()
include(GoogleTest)
gtest_discover_tests(camera_tool_call_tests)
