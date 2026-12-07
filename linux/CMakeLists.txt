# Linux backend: kallesync, the userside audio bridge, setup_auth, and kmscap (the screen
# capture server, a separate GPL-3.0 program with its own CMake project in kmscap/).
# compile.sh builds the same programs without CMake.
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(ALSA REQUIRED)
pkg_check_modules(KALLESYNC_TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg)
pkg_check_modules(KALLESYNC_PULSE REQUIRED IMPORTED_TARGET libpulse-simple libpulse)
# Older libpam0g-dev ships no pam.pc, so find PAM directly.
find_library(PAM_LIBRARY pam REQUIRED)
find_path(PAM_INCLUDE_DIR security/pam_appl.h REQUIRED)

# ---- kallesync: the backend --------------------------------------------------------------
add_executable(kallesync
    main.cpp
    config.cpp
    threadStructures.cpp
    capture.cpp
    SetSettings.cpp
    frameComp.cpp
    udp.cpp
    Controls.cpp
    kbm.cpp
    memoryServer.cpp
    audio.cpp
    session.cpp
    launcher.cpp
    kmscapture/kmscapture.cpp)
# kmscapture talks to the kmscap server over its socket and needs only kmscap's MIT
# protocol headers. Never add kmscap/src (the GPL server) here: the
# kallesync_license_boundary test fails if any KalleSync source includes it.
target_include_directories(kallesync PRIVATE kmscap/protocol)
target_include_directories(kallesync SYSTEM PRIVATE "${PAM_INCLUDE_DIR}")
target_link_libraries(kallesync PRIVATE
    kallesync_shared
    kallesync_options
    PkgConfig::KALLESYNC_TURBOJPEG
    ALSA::ALSA
    Threads::Threads
    "${PAM_LIBRARY}")

# ---- audio bridge: runs as the desktop user ----------------------------------------------
# install.sh installs it as /usr/local/libexec/kallesync/audio.
add_executable(kallesync-audio userside/audio.cpp)
target_link_libraries(kallesync-audio PRIVATE kallesync_options PkgConfig::KALLESYNC_PULSE)

# ---- setup_auth: writes the auth key -------------------------------------------------------
# install.sh installs it as /usr/local/sbin/kallesync-setup-auth.
add_executable(setup_auth "${kallesync_SOURCE_DIR}/shared/crypto/setup_auth.cpp")
target_link_libraries(setup_auth PRIVATE kallesync_shared kallesync_options)

# ---- kmscap ----------------------------------------------------------------------------------
option(KALLESYNC_BUILD_KMSCAP "Build kmscap, the screen capture server (GPL-3.0, linux/kmscap)" ON)
if(KALLESYNC_BUILD_KMSCAP)
    add_subdirectory(kmscap)
endif()

# KalleSync is MIT and only talks to kmscap over its socket. Check that no KalleSync source
# includes a kmscap server file and that no KalleSync program contains kmscap server code.
add_test(NAME kallesync_license_boundary
    COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/kmscap/tools/check_license_boundary.sh" --kallesync
            "${CMAKE_BINARY_DIR}/compile_commands.json"
            "${CMAKE_CURRENT_SOURCE_DIR}/kmscap"
            $<TARGET_FILE:kallesync> $<TARGET_FILE:kallesync-audio> $<TARGET_FILE:setup_auth>)
