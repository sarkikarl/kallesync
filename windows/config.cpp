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
    s_config.handshakeRec  = 55071;
    s_config.handshakeSend = 55070;
    s_config.linuxWidth  = 1920;
    s_config.linuxHeight = 1080;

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
        password);

    // Zero credentials from memory
    SecureZeroMemory(password, sizeof(password));
    SecureZeroMemory(username, sizeof(username));

    if (!cfg.auth_ok) {
        printf("Authentication failed — cannot connect.\n");
        return;
    }

    if (!cfg.login_ok) {
        printf("Login failed — session not started.\n");
        return;
    }

    s_config.kbmSendPort  = cfg.kbmSend;
    s_config.kbmRecvPort  = cfg.kbmRecv;
    s_config.audioPort    = cfg.audio;
    s_config.displayPort  = cfg.display;
    s_config.sessionKeys  = cfg.keys;

    printf("Connected — session active, all ports assigned.\n");
    g_config = &s_config;
}
