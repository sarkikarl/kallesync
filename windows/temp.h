#pragma once
#include <cstdint>
#include "crypto/handshake.hpp"

// Performs the full authenticated handshake + login with Linux (handshake version 2, see
// shared/crypto/handshake.hpp).
// authPassword: the KalleSync password. The auth key is derived from it with Argon2id,
//   using the salt and cost in Linux's challenge, and wiped once the handshake key is made.
//   The caller wipes the password.
// username/password: Linux login credentials, sealed with the handshake key and sent with
//   the response. Linux does PAM + session creation and waits for its screen size before
//   replying with HandshakeConfig.
// Only packets from ip count, and every wait has a time limit. What went wrong is printed
// to the console.
// Returns HandshakeConfig: check auth_ok AND login_ok.
HandshakeConfig tempHandshake(const char* ip,
                               uint16_t sendPort,
                               uint16_t recvPort,
                               const char* authPassword,
                               const char* username,
                               const char* password,
                               uint16_t kbmRecv,
                               uint16_t audio,
                               uint16_t display);
