#pragma once
#include <cstdint>
#include "../crypto/crypto.hpp"

struct AppConfig {
    char     linuxIP[16];
    uint16_t handshakeRec;
    uint16_t handshakeSend;
    uint16_t kbmSendPort;    // port Linux sends KBM on  (Windows listens here)
    uint16_t kbmRecvPort;    // port Linux recvs on      (Windows sends here)
    uint16_t audioPort;      // reserved — audio disabled until frontend
    uint16_t displayPort;    // port Linux sends capture frames on (Windows IOCP listens here)
    uint16_t linuxWidth;     // Linux screen width  (for mouse coordinate scaling)
    uint16_t linuxHeight;    // Linux screen height
    crypto::SessionKeys sessionKeys;  // set by handshake, used for all encryption
};

extern const AppConfig* g_config;

void InitConfig();
