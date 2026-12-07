# Code both sides build: the wire protocol, the UDP helpers and crypto/.
# Consumers include "protocol.h", "frame.h", "udpClient.h", "udpServer.h",
# "crypto/crypto.hpp" and "crypto/handshake.hpp". crypto/setup_auth.cpp is a Linux-only
# tool, built in linux/.
add_library(kallesync_shared STATIC
    udpClient.cpp
    udpServer.cpp
    udpClient.h
    udpServer.h
    protocol.h
    frame.h
    crypto/crypto.hpp
    crypto/handshake.hpp)
target_include_directories(kallesync_shared PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(kallesync_shared PRIVATE kallesync_options)

# libsodium does all the crypto (crypto/crypto.hpp). Windows gets it from vcpkg (see
# vcpkg.json), Linux from the system: apt install libsodium-dev.
if(WIN32)
    find_package(unofficial-sodium CONFIG REQUIRED)
    # ws2_32: Winsock.
    target_link_libraries(kallesync_shared PUBLIC ws2_32 unofficial-sodium::sodium)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(KALLESYNC_SODIUM REQUIRED IMPORTED_TARGET libsodium)
    target_link_libraries(kallesync_shared PUBLIC PkgConfig::KALLESYNC_SODIUM)
endif()

# Unit tests for crypto/, the handshake and frame.h, in tests/. Built when GoogleTest is
# found: apt install libgtest-dev.
find_package(GTest)
if(GTest_FOUND)
    add_executable(kallesync_shared_tests tests/test_crypto.cpp tests/test_handshake.cpp
                                          tests/test_frame.cpp)
    target_link_libraries(kallesync_shared_tests PRIVATE kallesync_shared kallesync_options GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(kallesync_shared_tests)
else()
    message(STATUS "GoogleTest not found (apt install libgtest-dev): KalleSync's unit tests skipped")
endif()
