// config.cpp
#include "config.h"
#include <cstring>
#include <fstream>

static AppConfig s_config;
const AppConfig* g_config = nullptr;
#include "SetSettings.h"


void setWinPorts(uint16_t kbmRecv, uint16_t audio, uint16_t display) {
    s_config.toWin.kbmRecvPort = kbmRecv;
    s_config.toWin.audioPort   = audio;
    s_config.toWin.displayPort = display;
}


static void loadSettings(const char* path)
{
    std::ifstream f(path);
    if (!f) {
        std::ofstream out(path);
        out << "winIp=" << IntToIp(s_config.winIp) << "\n"
            << "handshakePortRec=" << s_config.handshakePortRec << "\n"
            << "handshakePortSend=" << s_config.handshakePortSend << "\n"
            << "kbmRecvPort=" << s_config.toWin.kbmRecvPort << "\n"
            << "audioPort=" << s_config.toWin.audioPort << "\n"
            << "displayPort=" << s_config.toWin.displayPort << "\n"
            << "startMain=" << (s_config.startMain ? "true" : "false") << "\n";
        fprintf(stderr, "Config: created default %s\n", path);
        return;
    }

    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);

        if      (key == "winIp")             s_config.winIp = ipToInt(val.c_str());
        else if (key == "handshakePortRec")  s_config.handshakePortRec  = (uint16_t)std::stoi(val);
        else if (key == "handshakePortSend") s_config.handshakePortSend = (uint16_t)std::stoi(val);
        else if (key == "kbmRecvPort")       s_config.toWin.kbmRecvPort = (uint16_t)std::stoi(val);
        else if (key == "audioPort")         s_config.toWin.audioPort   = (uint16_t)std::stoi(val);
        else if (key == "displayPort")       s_config.toWin.displayPort = (uint16_t)std::stoi(val);
        else if (key == "startMain") s_config.startMain = (val == "true" || val == "1");
    }
}




udpServer InitConfig() {//it will grab the preloaded configuration and keys from the backend tmp folder and load the values here
    s_config.linIp = getLocalIP();
    s_config.winIp = ipToInt("192.168.1.101");
    s_config.handshakePortRec = 55070;
    s_config.handshakePortSend = 55071;

    //telementry/kbm server start here and grab the random address
    udpServer tServer;
    tServer.in = INVALID_SOCKET;
    for (uint32_t port = 49152; port <= 65535 && tServer.in == INVALID_SOCKET; port++) {
        tServer = udpServerStart("any", (uint16_t)port, 1024);
    }
    s_config.toWin.kbmSendPort = tServer.port;//receives tele on this

    //cliets only should be passed via handshake
    s_config.toWin.kbmRecvPort = 55080;
    s_config.toWin.audioPort = 55069;//client only will pull from windows
    s_config.toWin.displayPort = 55059;//client only will pull from windows
    s_config.startMain = true;
    loadSettings("settings.kalle");
    g_config = &s_config;
    return tServer;
}



