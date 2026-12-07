// config.h
#pragma once
#include <cstdint>
#include <string>
#include "udpServer.h"

// Standard locations (FHS). install.sh creates both. --config picks another settings
// file, and authKey= in it another key file.
constexpr const char* DEFAULT_CONFIG_PATH   = "/etc/kallesync/kallesync.conf";
constexpr const char* DEFAULT_AUTH_KEY_PATH = "/etc/kallesync/auth.key";

struct ConfigToWin{
    uint16_t kbmSendPort;   // Linux receives telemetry/KBM on this (picked at startup)
    uint16_t kbmRecvPort;   // Windows' listen ports, 0 until the handshake sets them
    uint16_t audioPort;
    uint16_t displayPort;
};

struct AppConfig {
    uint32_t linIp;
    uint32_t winIp;
    uint16_t handshakePortRec;
    uint16_t handshakePortSend;
    ConfigToWin toWin;
    std::string authKeyPath;
    std::string configPath;   // the settings file in use (--config or the default), for messages
};

extern const AppConfig* g_config;

void setWinPorts(uint16_t kbmRecv, uint16_t audio, uint16_t display);

// Loads settings over the built-in defaults. configPath nullptr means DEFAULT_CONFIG_PATH,
// which may be missing (defaults are used). A path given with --config must exist.
udpServer InitConfig(const char* configPath);
