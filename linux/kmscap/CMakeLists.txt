# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
cmake_minimum_required(VERSION 3.20)

project(kmscap
    VERSION 0.1.0
    DESCRIPTION "Video-only KMS/DRM screen capture server with a Unix socket protocol"
    HOMEPAGE_URL "https://github.com/sarkikarl/kallesync"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(KMSCAP_BUILD_CLIENT "Build kmscap-client (MIT, needs KalleSync's linux/frameComp.cpp)" ON)
option(KMSCAP_BUILD_TESTS "Build unit and end-to-end tests" ON)

set(KMSCAP_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wno-missing-field-initializers)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(DRM REQUIRED IMPORTED_TARGET libdrm)
pkg_check_modules(GBM REQUIRED IMPORTED_TARGET gbm)
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(GLES REQUIRED IMPORTED_TARGET glesv2)
pkg_check_modules(LIBCAP REQUIRED IMPORTED_TARGET libcap)

# ---- server (GPL-3.0-only) -----------------------------------------------------------------
add_library(kmscap_core STATIC
    src/caps.cpp
    src/cpu_compose.cpp
    src/gpu.cpp
    src/kms_reader.cpp
    src/monitors.cpp
    src/pixel.cpp
    src/session.cpp
    src/stream.cpp
    src/synthetic_reader.cpp
    src/util.cpp)
target_include_directories(kmscap_core PUBLIC src protocol)
target_compile_definitions(kmscap_core PUBLIC KMSCAP_VERSION_STRING="${PROJECT_VERSION}")
target_compile_options(kmscap_core PRIVATE ${KMSCAP_WARNINGS})
target_link_libraries(kmscap_core PUBLIC
    PkgConfig::DRM PkgConfig::GBM PkgConfig::EGL PkgConfig::GLES PkgConfig::LIBCAP Threads::Threads)

add_executable(kmscap src/main.cpp)
target_link_libraries(kmscap PRIVATE kmscap_core)
target_compile_options(kmscap PRIVATE ${KMSCAP_WARNINGS})

install(TARGETS kmscap RUNTIME DESTINATION bin)

# ---- test client (MIT) -----------------------------------------------------------------------
# Built as its own CMake project so it can never pick up the server's sources or libraries.
if(KMSCAP_BUILD_CLIENT)
    add_subdirectory(client)
endif()

# ---- tests -----------------------------------------------------------------------------------
if(KMSCAP_BUILD_TESTS)
    enable_testing()
    find_package(GTest)
    if(GTest_FOUND)
        add_executable(kmscap_tests
            tests/test_pixel.cpp
            tests/test_monitors.cpp
            tests/test_protocol.cpp
            tests/test_cpu_compose.cpp
            tests/test_gpu_output.cpp)
        target_link_libraries(kmscap_tests PRIVATE kmscap_core GTest::gtest_main)
        target_compile_options(kmscap_tests PRIVATE ${KMSCAP_WARNINGS})
        include(GoogleTest)
        gtest_discover_tests(kmscap_tests)
    else()
        message(STATUS "GoogleTest not found (apt install libgtest-dev): unit tests skipped")
    endif()

    if(KMSCAP_BUILD_CLIENT)
        # Server with the CPU test pattern + client checking colours over the real socket.
        # Needs no GPU and no privileges.
        add_test(NAME e2e_cpu_pattern
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh $<TARGET_FILE:kmscap> $<TARGET_FILE:kmscap-client>
                    cpu XR24 ${CMAKE_CURRENT_BINARY_DIR}/e2e-cpu)
        add_test(NAME e2e_cpu_pattern_xbgr_resize
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh $<TARGET_FILE:kmscap> $<TARGET_FILE:kmscap-client>
                    cpu XB24 ${CMAKE_CURRENT_BINARY_DIR}/e2e-cpu-xb24 --test-resize 1)
        # Same through the GPU import path (tiled/compressed source buffers). Skipped (exit 77)
        # without a usable render node.
        add_test(NAME e2e_gpu_pattern
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh $<TARGET_FILE:kmscap> $<TARGET_FILE:kmscap-client>
                    gpu XR24 ${CMAKE_CURRENT_BINARY_DIR}/e2e-gpu)
        set_tests_properties(e2e_gpu_pattern PROPERTIES SKIP_RETURN_CODE 77)
        # compile_commands.json is written to the top build folder, also when kmscap is
        # built from KalleSync's top-level CMakeLists.txt.
        add_test(NAME license_boundary
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_license_boundary.sh
                    ${CMAKE_BINARY_DIR}/compile_commands.json $<TARGET_FILE:kmscap-client>
                    ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
endif()
