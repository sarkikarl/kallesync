// config.h
#pragma once
#include <cstdint>
#include "udpServer.h"
struct ConfigToWin{
    uint16_t kbmSendPort;
    uint16_t kbmRecvPort;
    uint16_t audioPort;
    uint16_t displayPort;
};

struct AppConfig {
    uint32_t linIp;
    uint32_t winIp;
    uint16_t handshakePortRec;
    uint16_t handshakePortSend;
    ConfigToWin toWin;
    bool startMain;
};

extern const AppConfig* g_config;

void setWinPorts(uint16_t kbmRecv, uint16_t audio, uint16_t display);

udpServer InitConfig();