# KalleSync: the Linux backend (linux/), the Windows viewer (windows/) and the code both
# sides build (shared/). Each platform builds only its own side. Use a preset:
#   cmake --preset linux-release   && cmake --build --preset linux-release
#   cmake --preset windows-release && cmake --build --preset windows-release
cmake_minimum_required(VERSION 3.21)

project(kallesync
    VERSION 0.1.0
    DESCRIPTION "Remote desktop for your own LAN: Linux streams its screen and audio to a Windows viewer"
    HOMEPAGE_URL "https://github.com/sarkikarl/kallesync"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# compile_commands.json: read by the license boundary test and by editors.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Every program lands in <build>/bin (<build>/bin/<config> with Visual Studio generators).
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

enable_testing()

# Compiler options for KalleSync's own targets. kmscap sets its own.
add_library(kallesync_options INTERFACE)
if(MSVC)
    # /sdl and /permissive- were on in the old Visual Studio project. /utf-8: the sources are UTF-8.
    target_compile_options(kallesync_options INTERFACE /W4 /permissive- /sdl /utf-8)
else()
    target_compile_options(kallesync_options INTERFACE -Wall -Wextra)
endif()

add_subdirectory(shared)

if(WIN32)
    add_subdirectory(windows)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_subdirectory(linux)
else()
    message(FATAL_ERROR "KalleSync builds on Linux (the backend) and Windows (the viewer), not on ${CMAKE_SYSTEM_NAME}.")
endif()
