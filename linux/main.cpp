// KalleSync Linux Backend - main.cpp

#include "capture.h"
#include "audio.h"
#include "frameComp.h"
#include "udp.h"
#include "kbm.h"
#include "SetSettings.h"
#include "memoryServer.h"
#include "Controls.h"
#include "udpClient.h"
#include "udpServer.h"
#include "threadStructures.h"
#include "config.h"
#include "protocol.h"
#include "MainInterface.h"
#include "main.h"
#include "crypto/handshake.hpp"
#include "session.h"
#include "launcher.h"

#include <thread>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>

//=============================================================================
// GLOBALS
//=============================================================================

static ToLinux  incoming;
static FromLinux outgoing;

//=============================================================================
// SHUTDOWN
//=============================================================================

void shutdownApplication() {
    g_winState.back()->captureCmd = KCMD_STOP;
    g_winState.swap();
    *g_winState.back() = *g_winState.front();
}

void signalHandler(int signum) {
    printf("Signal (%d) received, shutting down.\n", signum);
    shutdownApplication();
    exit(signum);
}

//=============================================================================
// HANDSHAKE — 3-step auth + session key exchange
//=============================================================================

static bool loadAuthKey(uint8_t auth_key[crypto::KEY_SIZE]) {
    FILE* f = fopen("auth.key", "rb");
    if (!f) {
        printf("ERROR: auth.key not found. Run setup_auth first.\n");
        return false;
    }
    size_t n = fread(auth_key, 1, crypto::KEY_SIZE, f);
    fclose(f);
    if (n != crypto::KEY_SIZE) {
        printf("ERROR: auth.key is corrupt (expected %zu bytes).\n", crypto::KEY_SIZE);
        return false;
    }
    return true;
}

static SessionInfo g_sessionInfo;

static bool handshake(udpServer& server, udpClient& client) {
    uint8_t auth_key[crypto::KEY_SIZE];
    if (!loadAuthKey(auth_key)) return false;

    printf("Waiting for Windows hello on port %u...\n", g_config->handshakePortRec);

    // Step 1: Wait for "KALLE\0\0\0" hello from Windows
    while (!udpServerGet(server)) { usleep(1000); }
    if (server.bytesReceived < KALLE_HELLO_LEN ||
        memcmp(server.buf, KALLE_HELLO, KALLE_HELLO_LEN) != 0) {
        printf("Handshake: unexpected hello packet — aborting\n");
        return false;
    }

    // Step 2: Send challenge
    HandshakeChallenge chall;
    crypto::gen_challenge(chall.challenge);
    udpSend(reinterpret_cast<const char*>(&chall), sizeof(chall), client);

    // Step 3: Receive HMAC response + encrypted credentials
    while (!udpServerGet(server)) { usleep(1000); }
    if (server.bytesReceived < (int)sizeof(HandshakeResponse)) {
        printf("Handshake: response too short\n");
        return false;
    }
    HandshakeResponse resp;
    memcpy(&resp, server.buf, sizeof(resp));

    // Step 4: Verify HMAC
    if (!crypto::verify_response(auth_key, chall.challenge, resp.response)) {
        printf("Handshake: authentication FAILED — wrong password or spoofed connection\n");
        HandshakeConfig reject = {};
        reject.auth_ok = 0;
        reject.login_ok = 0;
        udpSend(reinterpret_cast<const char*>(&reject), sizeof(reject), client);
        return false;
    }

    printf("Handshake: HMAC verified — decrypting login credentials...\n");

    // Step 5: Decrypt login credentials from the response
    g_sessionKeys = crypto::gen_session_keys();

    HandshakeConfig cfg = {};
    cfg.auth_ok = 1;
    cfg.kbmSend  = g_config->toWin.kbmSendPort;
    cfg.kbmRecv  = g_config->toWin.kbmRecvPort;
    cfg.audio    = g_config->toWin.audioPort;
    cfg.display  = g_config->toWin.displayPort;
    cfg.keys     = g_sessionKeys;

    uint8_t login_dec[sizeof(LoginRequest)];
    size_t login_dec_len = crypto::decrypt_packet(
        auth_key,
        resp.login_enc, resp.login_enc_len,
        login_dec);

    // Done with auth_key
    explicit_bzero(auth_key, sizeof(auth_key));

    if (login_dec_len != sizeof(LoginRequest)) {
        printf("Handshake: failed to decrypt login credentials\n");
        cfg.login_ok = 0;
        cfg.login_error = LE_BAD_CREDS;
        udpSend(reinterpret_cast<const char*>(&cfg), sizeof(cfg), client);
        return false;
    }

    LoginRequest req;
    memcpy(&req, login_dec, sizeof(req));
    req.username[63]  = '\0';
    req.password[127] = '\0';
    explicit_bzero(login_dec, sizeof(login_dec));

    printf("Handshake: authenticating user '%s' via PAM...\n", req.username);

    // Step 6: PAM authentication
    if (!pamAuthenticate(req.username, req.password)) {
        printf("Handshake: PAM authentication failed\n");
        explicit_bzero(req.password, sizeof(req.password));
        cfg.login_ok = 0;
        cfg.login_error = LE_BAD_CREDS;
        udpSend(reinterpret_cast<const char*>(&cfg), sizeof(cfg), client);
        return false;
    }
    explicit_bzero(req.password, sizeof(req.password));

    // Step 7: Find or create user session
    if (waitForSession(req.username, g_sessionInfo, 3)) {
        printf("Handshake: existing session detected\n");
    } else {
        printf("Handshake: no session — starting GDM autologin...\n");
        if (!gdmStartSession(req.username)) {
            cfg.login_ok = 0;
            cfg.login_error = LE_SESSION_FAIL;
            udpSend(reinterpret_cast<const char*>(&cfg), sizeof(cfg), client);
            return false;
        }
        if (!waitForSession(req.username, g_sessionInfo, 60)) {
            gdmCleanupAutologin();
            cfg.login_ok = 0;
            cfg.login_error = LE_TIMEOUT;
            udpSend(reinterpret_cast<const char*>(&cfg), sizeof(cfg), client);
            return false;
        }
        gdmCleanupAutologin();
    }

    applySessionEnv(g_sessionInfo);
    cfg.login_ok = 1;
    cfg.login_error = LE_NONE;

    // Step 8: Send config with session keys + login success
    udpSend(reinterpret_cast<const char*>(&cfg), sizeof(cfg), client);
    printf("Handshake complete — authenticated, logged in, session keys active.\n");
    return true;
}

//=============================================================================
// TELEMETRY HELPERS
//=============================================================================

static void handleTelementry() {
    if (g_linuxState.front()->captureState == TS_IDLE &&
        g_config->toWin.displayPort != 0 &&
        g_winState.front()->captureCmd != KCMD_STOP) {
        std::thread capture_t(capture);
        capture_t.detach();
    }

    if (g_linuxState.front()->audioState == TS_IDLE &&
        g_config->toWin.audioPort != 0 &&
        g_winState.front()->captureCmd != KCMD_STOP) {
        std::thread audio_t(audioCapture);
        audio_t.detach();
    }
}

static const char* tsName(uint8_t s) {
    switch (s) {
        case TS_IDLE:     return "IDLE";
        case TS_RUNNING:  return "RUN";
        case TS_ERROR:    return "ERR";
        case TS_STOPPING: return "STOP";
        default:          return "?";
    }
}

static const char* aeName(uint8_t e) {
    switch (e) {
        case AE_NONE:     return "NONE";
        case AE_DISPLAY:  return "DISPLAY";
        case AE_SHM:      return "SHM";
        case AE_CAPTURE:  return "CAPTURE";
        case AE_COMPRESS: return "COMPRESS";
        case AE_SEND:     return "SEND";
        case AE_SOCKET:   return "SOCKET";
        case AE_VIEWPORT: return "VIEWPORT";
        case AE_KBM_HOOK: return "KBM_HOOK";
        default:          return "?";
    }
}

//=============================================================================
// MAIN
//=============================================================================

int main(int argc, char** argv) {
    signal(SIGINT, signalHandler);

    InitConfig();
    InitThreadStructures();

    g_linuxState.back()->mainState = TS_RUNNING;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();

    printf("Init complete.\n");

    // --- Handshake (blocking until Windows connects and authenticates) ---
    udpServer handshakeServer = udpServerStart("any", g_config->handshakePortRec, 1024);
    udpClient handshakeClient = udpClientStart(IntToIp(g_config->winIp).c_str(),
                                               g_config->handshakePortSend);
    if (!handshake(handshakeServer, handshakeClient)) {
        printf("Handshake failed — exiting.\n");
        return 1;
    }

    // Done with handshake ports
    udpServerCleanUp(handshakeServer);
    udpClientCleanup(handshakeClient);

    printf("Session ready, DISPLAY=%s\n", g_sessionInfo.display.c_str());

    // Launch audio bridge as the logged-in user
    launchAudioBridge(g_sessionInfo.uid, g_sessionInfo.gid,
                      g_sessionInfo.xdg_runtime.c_str(),
                      g_sessionInfo.pulse_server.c_str(),
                      g_sessionInfo.display.c_str());

    // --- Telemetry loop ---
    udpServer tServer = udpServerStart("any", g_config->toWin.kbmSendPort, 1024);
    udpClient tClient = udpClientStart(IntToIp(g_config->winIp).c_str(),
                                       g_config->toWin.kbmRecvPort);

    struct timeval tv = { 0, 100000 };
    setsockopt(tServer.in, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    printf("Telemetry loop: recv port %u  send port %u\n",
           g_config->toWin.kbmSendPort, g_config->toWin.kbmRecvPort);

    // Per-direction telem counters — different stream_ids prevent nonce reuse with same key
    static uint64_t telemSendCounter = 0;  // Linux→Windows, stream_id=0
    int debugTick = 0;

    // Encrypted output buffer (stack — FromLinux is tiny)
    uint8_t enc_out[sizeof(FromLinux) + crypto::OVERHEAD];
    // Decrypted input buffer
    uint8_t dec_in[sizeof(ToLinux)];

    while (true) {
        if (udpServerGet(tServer)) {
            // Decrypt incoming ToLinux from Windows (stream_id=1 = Windows→Linux)
            size_t dec_len = crypto::decrypt_packet(
                g_sessionKeys.telemKey,
                reinterpret_cast<const uint8_t*>(tServer.buf),
                (size_t)tServer.bytesReceived,
                dec_in);

            if (dec_len == sizeof(ToLinux)) {
                memcpy(&incoming, dec_in, sizeof(ToLinux));

                *g_winState.back() = incoming.winState;
                g_winState.swap();
                *g_winState.back() = *g_winState.front();

                Kbm(incoming.kbm);
                handleTelementry();
            }
            // If dec_len==0 auth failed — silently drop (spoofed/corrupt packet)
        }

        // Encrypt and send FromLinux to Windows (stream_id=0 = Linux→Windows)
        outgoing.linuxState = *g_linuxState.front();
        size_t enc_len = crypto::encrypt_packet(
            g_sessionKeys.telemKey,
            telemSendCounter++, 0,
            reinterpret_cast<const uint8_t*>(&outgoing), sizeof(outgoing),
            enc_out);
        udpSend(reinterpret_cast<const char*>(enc_out), enc_len, tClient);

        if (++debugTick >= 70) {
            debugTick = 0;
            const LinuxState& ls = *g_linuxState.front();
            const WinState&   ws = *g_winState.front();

            printf("[LIN] cap:%s main:%s aud:%s err:%s | capTime:%uus res:%ux%u q:%u\n",
                   tsName(ls.captureState), tsName(ls.mainState), tsName(ls.audioState), aeName(ls.error),
                   ls.captureFrameUs, ls.captureWidth, ls.captureHeight, ls.compQuality);

            printf("[WIN] kbm:%s vp:%s cmd:%u err:%s | frameTime:%uus dropped:%u\n",
                   tsName(ws.kbmState), tsName(ws.viewportState),
                   ws.captureCmd, aeName(ws.error),
                   ws.frameTimeUs, ws.droppedFrames);
        }
    }

    return 0;
}
