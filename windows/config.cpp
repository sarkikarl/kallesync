#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "config.h"
#include "temp.h"
#include "udpServer.h"
#include "udpClient.h"
#include "protocol.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

static AppConfig s_config;
const AppConfig* g_config = nullptr;

static const char* SETTINGS_PATH = "settings.kalle";

// Probe for a free port starting at 'start'. Closes it again; the real thread binds it later.
static uint16_t findFreePort(uint32_t start)
{
    for (uint32_t p = start; p <= 65535; p++) {
        udpServer s = udpServerStart("any", (uint16_t)p, 16);
        if (s.in != INVALID_SOCKET) {
            udpServerCleanUp(s);
            return (uint16_t)p;
        }
    }
    return 0;
}

// Prompt for input with optional echo disable (for passwords)
static void promptString(const char* prompt, char* buf, size_t buf_size, bool hide_echo) {
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    DWORD  mode = 0;
    GetConsoleMode(hIn, &mode);
    if (hide_echo)
        SetConsoleMode(hIn, mode & ~ENABLE_ECHO_INPUT);

    printf("%s", prompt);
    fflush(stdout);

    DWORD nread = 0;
    ReadConsoleA(hIn, buf, (DWORD)(buf_size - 1), &nread, nullptr);
    printf("\n");

    // Strip trailing CR/LF
    for (int i = (int)nread - 1; i >= 0; i--) {
        if (buf[i] == '\r' || buf[i] == '\n') buf[i] = '\0';
        else break;
    }

    if (hide_echo)
        SetConsoleMode(hIn, mode);
}

// Derive auth key from password
static void promptAuthKey(uint8_t auth_key[crypto::KEY_SIZE]) {
    char password[256] = {};
    promptString("KalleSync — enter password: ", password, sizeof(password), true);
    crypto::derive_auth_key(password, auth_key);
    SecureZeroMemory(password, sizeof(password));
}

static std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// Parses a dotted IPv4 address into out (written back in plain form, so it always fits).
// Leaves out untouched and returns false if s isn't one.
static bool parseIPv4(const std::string& s, char (&out)[16]) {
    unsigned a, b, c, d;
    char extra;
    if (sscanf_s(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra, (unsigned)sizeof(extra)) != 4)
        return false;
    if (a > 255 || b > 255 || c > 255 || d > 255) return false;
    snprintf(out, sizeof(out), "%u.%u.%u.%u", a, b, c, d);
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

// First run: ask for the Linux machine's IP, then write settings.kalle with it and the
// default handshake ports, so later runs don't ask again.
static void createSettings(const char* path) {
    printf("No %s found, first-time setup.\n", path);
    for (;;) {
        char prompt[64];
        char buf[64] = {};
        snprintf(prompt, sizeof(prompt), "Linux IP address [%s]: ", s_config.linuxIP);
        promptString(prompt, buf, sizeof(buf), false);
        std::string in = trim(buf);
        if (in.empty()) break;                           // Enter keeps the default
        if (parseIPv4(in, s_config.linuxIP)) break;
        printf("'%s' is not an IPv4 address (example: 192.168.1.69).\n", in.c_str());
    }

    std::ofstream out(path);
    if (!out) {
        printf("Config: couldn't write %s, using these values for this run only.\n", path);
        return;
    }
    out << "linuxIp=" << s_config.linuxIP << "\n"
        << "handshakePortRec=" << s_config.handshakeRec << "\n"
        << "handshakePortSend=" << s_config.handshakeSend << "\n";
    printf("Config: created %s\n", path);
}

// Reads settings.kalle over the defaults already in s_config. A bad line is reported
// and skipped, so that setting keeps its default.
static void loadSettings(const char* path) {
    std::ifstream f(path);
    if (!f) {
        createSettings(path);
        return;
    }

    std::string line;
    int lineNo = 0;
    while (std::getline(f, line)) {
        lineNo++;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));

        bool ok;
        if      (key == "linuxIp")           ok = parseIPv4(val, s_config.linuxIP);
        else if (key == "handshakePortRec")  ok = parsePort(val, s_config.handshakeRec);
        else if (key == "handshakePortSend") ok = parsePort(val, s_config.handshakeSend);
        else {
            printf("Config: %s line %d: unknown key '%s', ignored.\n", path, lineNo, key.c_str());
            continue;
        }
        if (!ok)
            printf("Config: %s line %d: bad value '%s' for %s, using the default.\n",
                path, lineNo, val.c_str(), key.c_str());
    }
}

void InitConfig() {
    // Defaults; settings.kalle overrides them, and is created on first run.
    strcpy_s(s_config.linuxIP, "192.168.1.69");
    s_config.handshakeRec = 55071;
    s_config.handshakeSend = 55070;
    loadSettings(SETTINGS_PATH);

    // --- Pick the three ports Windows listens on ---
    s_config.kbmRecvPort = findFreePort(49152);
    s_config.audioPort = findFreePort(s_config.kbmRecvPort + 1);
    s_config.displayPort = findFreePort(s_config.audioPort + 1);
    if (!s_config.kbmRecvPort || !s_config.audioPort || !s_config.displayPort) {
        printf("No free ports in 49152-65535 — cannot connect.\n");
        return;
    }

    // --- Prompt for everything upfront ---
    uint8_t auth_key[crypto::KEY_SIZE];
    promptAuthKey(auth_key);

    printf("\n--- Linux session login ---\n");
    char username[64] = {};
    char password[128] = {};
    promptString("Linux username: ", username, sizeof(username), false);
    promptString("Linux password: ", password, sizeof(password), true);

    // --- Single handshake: auth + login + session creation ---
    printf("Connecting to Linux at %s (handshake ports %u/%u)...\n",
        s_config.linuxIP, s_config.handshakeSend, s_config.handshakeRec);

    HandshakeConfig cfg = tempHandshake(
        s_config.linuxIP,
        s_config.handshakeSend,
        s_config.handshakeRec,
        auth_key,
        username,
        password,
        s_config.kbmRecvPort,
        s_config.audioPort,
        s_config.displayPort);

    // Zero credentials and key from memory
    SecureZeroMemory(password, sizeof(password));
    SecureZeroMemory(username, sizeof(username));
    SecureZeroMemory(auth_key, sizeof(auth_key));

    if (!cfg.auth_ok) {
        printf("Authentication failed — cannot connect.\n");
        return;
    }

    if (!cfg.login_ok) {
        printf("Login failed — session not started.\n");
        return;
    }

    s_config.kbmSendPort = cfg.kbmSend;
    s_config.linuxWidth = cfg.linWidth;
    s_config.linuxHeight = cfg.linHeight;
    s_config.sessionKeys = cfg.keys;

    printf("Connected — Linux %ux%u, listening on kbm %u / audio %u / display %u.\n",
        s_config.linuxWidth, s_config.linuxHeight,
        s_config.kbmRecvPort, s_config.audioPort, s_config.displayPort);
    g_config = &s_config;
}
