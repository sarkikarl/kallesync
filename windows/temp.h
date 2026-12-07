#pragma once
#include <cstdint>
#include "crypto/handshake.hpp"

// Performs the full authenticated handshake + login with Linux.
// authPassword: the KalleSync password. The auth key is derived from it with Argon2id,
//   using the salt and cost in Linux's challenge, and wiped before this returns.
//   The caller wipes the password.
// username/password: Linux login credentials — encrypted with the auth key and
//   sent alongside the HMAC response. Linux does PAM + session creation
//   before replying with HandshakeConfig.
// Returns HandshakeConfig — check auth_ok AND login_ok.
HandshakeConfig tempHandshake(const char* ip,
                               uint16_t sendPort,
                               uint16_t recvPort,
                               const char* authPassword,
                               const char* username,
                               const char* password,
                               uint16_t kbmRecv,
                               uint16_t audio,
                               uint16_t display);
