# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
#
# kmscap-client. Can be built on its own (cmake -S client -B build-client) or from the
# top-level project. Uses only the MIT protocol headers and KalleSync's MIT frameComp.
cmake_minimum_required(VERSION 3.20)
project(kmscap_client VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg)

set(KMSCAP_PROTOCOL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../protocol" CACHE PATH "kmscap protocol headers (MIT)")
set(KALLESYNC_LINUX_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "KalleSync's linux/ directory (frameComp.cpp)")
if(NOT EXISTS "${KALLESYNC_LINUX_DIR}/frameComp.cpp")
    message(FATAL_ERROR "frameComp.cpp not found in KALLESYNC_LINUX_DIR=${KALLESYNC_LINUX_DIR}. "
                        "Pass -DKALLESYNC_LINUX_DIR=/path/to/KalleSync/linux, or -DKMSCAP_BUILD_CLIENT=OFF.")
endif()

# KalleSync's encoder, compiled unchanged. Only frameComp.h is put on the include path (copied),
# so nothing else from linux/ can be picked up by accident.
configure_file("${KALLESYNC_LINUX_DIR}/frameComp.h" "${CMAKE_CURRENT_BINARY_DIR}/kallesync/frameComp.h" COPYONLY)
add_library(kallesync_framecomp STATIC "${KALLESYNC_LINUX_DIR}/frameComp.cpp")
target_include_directories(kallesync_framecomp SYSTEM PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/kallesync")
target_link_libraries(kallesync_framecomp PUBLIC PkgConfig::TURBOJPEG)

add_executable(kmscap-client kmscap_client.cpp)
target_include_directories(kmscap-client PRIVATE "${KMSCAP_PROTOCOL_DIR}")
target_link_libraries(kmscap-client PRIVATE kallesync_framecomp PkgConfig::TURBOJPEG Threads::Threads)
target_compile_options(kmscap-client PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wno-missing-field-initializers)

install(TARGETS kmscap-client RUNTIME DESTINATION bin)
