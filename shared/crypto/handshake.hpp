#pragma once
// Handshake wire protocol — replaces temp.h / ConfigToWin
// Both sides include this. No dependency on anything Linux/Windows specific.
//
// Sequence (same two UDP ports as before: 55070 / 55071):
//
//  Linux (server)                     Windows (client)
//  ──────────────                     ────────────────
//  listen on 55071
//                    ← "KALLE\0\0\0" (8 bytes, hello)
//  send HandshakeChallenge →          derive the auth key: Argon2id(password,
//                                     salt and cost from the challenge)
//                    ← HandshakeResponse (HMAC + encrypted creds)
//  verify HMAC
//  decrypt creds, PAM auth, start GDM session, wait for the desktop session
//  send HandshakeConfig →             check auth_ok + login_ok
//  done                               done
//
// If HMAC fails: HandshakeConfig with auth_ok=0, login_ok=0.
// If HMAC ok but login fails: auth_ok=1, login_ok=0, login_error set.

#include <cstdint>
#include "crypto.hpp"

#define KALLE_HELLO "KALLE\0\0\0"
#define KALLE_HELLO_LEN 8

#pragma pack(push, 1)

// Linux → Windows (step 2)
struct HandshakeChallenge {
    uint8_t           challenge[crypto::CHALLENGE_SIZE];  // 32 bytes random
    crypto::KdfParams kdf;   // salt and Argon2id cost from auth.key; Windows derives the key with them
};

// Windows → Linux (step 3) — HMAC + encrypted Linux login credentials
struct HandshakeResponse {
    uint8_t  response[crypto::RESPONSE_SIZE];   // HMAC-SHA256(auth_key, challenge)
    uint16_t login_enc_len;                      // length of encrypted LoginRequest blob
    uint8_t  login_enc[192 + crypto::OVERHEAD];  // encrypted LoginRequest (username[64]+password[128])
    //receive windows server ports
    uint16_t winKbmRecv;    // Windows listens for telemetry here
    uint16_t winAudio;      // Windows listens for audio here
    uint16_t winDisplay;    // Windows listens for frames here
};

// Linux → Windows (step 4) — sent only after successful auth + login
struct HandshakeConfig {
    uint8_t          auth_ok;           // 1 = authenticated, 0 = rejected
    uint8_t          login_ok;          // 1 = session ready, 0 = login failed
    uint8_t          login_error;       // LoginError enum value
    uint16_t         kbmSend;           // Windows sends KBM on this port
    uint16_t         linHeight;          // linux height
    uint16_t         linWidth;           //linux display width
    crypto::SessionKeys keys;           // captureKey[32] + telemKey[32] + AudioKey[32]
};

#pragma pack(pop)

static_assert(sizeof(HandshakeChallenge) == 56,  "HandshakeChallenge wire size changed");
static_assert(sizeof(HandshakeResponse)  == 260, "HandshakeResponse wire size changed");
static_assert(sizeof(HandshakeConfig)    == 105, "HandshakeConfig wire size changed");
