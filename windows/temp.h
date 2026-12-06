#pragma once
#include <cstdint>
#include "../crypto/handshake.hpp"

// Performs the full authenticated handshake + login with Linux.
// auth_key: SHA256(password) derived by caller — zeroed here after use.
// username/password: Linux login credentials — encrypted with auth_key and
//   sent alongside the HMAC response. Linux does PAM + session creation
//   before replying with HandshakeConfig.
// Returns HandshakeConfig — check auth_ok AND login_ok.
HandshakeConfig tempHandshake(const char* ip,
                               uint16_t sendPort,
                               uint16_t recvPort,
                               uint8_t  auth_key[crypto::KEY_SIZE],
                               const char* username,
                               const char* password,
                               uint16_t kbmRecv,
                               uint16_t audio,
                               uint16_t display);
