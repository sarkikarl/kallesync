// config.cpp
#include "config.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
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


static std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// Parses a dotted IPv4 address. Leaves out untouched and returns false if s isn't one.
static bool parseIPv4(const std::string& s, uint32_t& out) {
    unsigned a, b, c, d;
    char extra;
    if (sscanf(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) return false;
    if (a > 255 || b > 255 || c > 255 || d > 255) return false;
    out = (a << 24) | (b << 16) | (c << 8) | d;
    return true;
}

static bool parsePort(const std::string& s, uint16_t& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    unsigned long v = strtoul(s.c_str(), &end, 10);
    if (*end != '\0' || v == 0 || v > 65535) return false;
    out = (uint16_t)v;
    return true;
}

static bool parseBool(const std::string& s, bool& out) {
    if (s == "true"  || s == "1") { out = true;  return true; }
    if (s == "false" || s == "0") { out = false; return true; }
    return false;
}

// Reads the settings file over the defaults already in s_config. The program never
// writes it: install.sh creates it. A bad line is reported and skipped, so that setting
// keeps its default. Returns false if the file can't be opened.
static bool loadSettings(const char* path)
{
    std::ifstream f(path);
    if (!f) {
        fprintf(stderr, "Config: can't read %s (%s).\n", path, strerror(errno));
        return false;
    }

    std::string line;
    int lineNo = 0;
    while (std::getline(f, line)) {
        lineNo++;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            fprintf(stderr, "Config: %s line %d: expected key=value, ignored.\n", path, lineNo);
            continue;
        }

        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));

        bool ok;
        if      (key == "winIp")             ok = parseIPv4(val, s_config.winIp);
        else if (key == "handshakePortRec")  ok = parsePort(val, s_config.handshakePortRec);
        else if (key == "handshakePortSend") ok = parsePort(val, s_config.handshakePortSend);
        else if (key == "startMain")         ok = parseBool(val, s_config.startMain);
        else if (key == "authKey") {
            ok = !val.empty();
            if (ok) s_config.authKeyPath = val;
        }
        // Written by older versions. The handshake sets these, so they have no effect.
        else if (key == "kbmRecvPort" || key == "audioPort" || key == "displayPort") continue;
        else {
            fprintf(stderr, "Config: %s line %d: unknown key '%s', ignored.\n",
                    path, lineNo, key.c_str());
            continue;
        }
        if (!ok)
            fprintf(stderr, "Config: %s line %d: bad value '%s' for %s, using the default.\n",
                    path, lineNo, val.c_str(), key.c_str());
    }
    printf("Config: loaded %s\n", path);
    return true;
}


udpServer InitConfig(const char* configPath) {
    // Built-in defaults. The settings file overrides them.
    s_config.linIp = getLocalIP();
    s_config.winIp = ipToInt("192.168.1.101");
    s_config.handshakePortRec = 55070;
    s_config.handshakePortSend = 55071;
    s_config.authKeyPath = DEFAULT_AUTH_KEY_PATH;
    s_config.startMain = true;

    //clients only should be passed via handshake
    s_config.toWin.kbmRecvPort = 55080;
    s_config.toWin.audioPort = 55069;//client only will pull from windows
    s_config.toWin.displayPort = 55059;//client only will pull from windows

    if (configPath) {
        if (!loadSettings(configPath)) exit(1);   // asked for this file: don't guess
    } else if (!loadSettings(DEFAULT_CONFIG_PATH)) {
        fprintf(stderr, "Config: using built-in defaults (Windows IP %s). "
                        "Run sudo ./install.sh to create %s.\n",
                IntToIp(s_config.winIp).c_str(), DEFAULT_CONFIG_PATH);
    }

    //telementry/kbm server start here and grab the random address
    udpServer tServer;
    tServer.in = INVALID_SOCKET;
    for (uint32_t port = 49152; port <= 65535 && tServer.in == INVALID_SOCKET; port++) {
        tServer = udpServerStart("any", (uint16_t)port, 1024);
    }
    s_config.toWin.kbmSendPort = tServer.port;//receives tele on this

    g_config = &s_config;
    return tServer;
}
