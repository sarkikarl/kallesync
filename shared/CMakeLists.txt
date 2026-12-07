# Code both sides build: the wire protocol, the UDP helpers and crypto/.
# Consumers include "protocol.h", "udpClient.h", "udpServer.h", "crypto/crypto.hpp" and
# "crypto/handshake.hpp". crypto/setup_auth.cpp is a Linux-only tool, built in linux/.
add_library(kallesync_shared STATIC
    udpClient.cpp
    udpServer.cpp
    udpClient.h
    udpServer.h
    protocol.h
    crypto/crypto.hpp
    crypto/handshake.hpp)
target_include_directories(kallesync_shared PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(kallesync_shared PRIVATE kallesync_options)

if(WIN32)
    # ws2_32: Winsock. bcrypt: BCryptGenRandom in crypto/crypto.hpp.
    target_link_libraries(kallesync_shared PUBLIC ws2_32 bcrypt)
endif()
