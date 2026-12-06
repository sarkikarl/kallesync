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

static AppConfig s_config;
const AppConfig* g_config = nullptr;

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

void InitConfig() {
    strcpy_s(s_config.linuxIP, "192.168.1.69");
    s_config.handshakeRec = 55071;
    s_config.handshakeSend = 55070;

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
    printf("Connecting to Linux...\n");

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
