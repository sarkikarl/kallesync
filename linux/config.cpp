// config.cpp
#include "config.h"
#include <cstring>

static AppConfig s_config;
const AppConfig* g_config = nullptr;
#include "SetSettings.h"

void InitConfig() {//it will grab the preloaded configuration and keys from the backend tmp folder and load the values here
    s_config.linIp = getLocalIP();
    s_config.winIp = ipToInt("192.168.1.101");
    s_config.handshakePortRec = 55070;
    s_config.handshakePortSend = 55071;
    s_config.toWin.kbmSendPort = 55079;
    s_config.toWin.kbmRecvPort = 55080;
    s_config.toWin.audioPort = 55069;
    s_config.toWin.displayPort = 55059;
    s_config.startMain = true;
    g_config = &s_config;
}



