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
#include "handshake.h"
#include "session.h"
#include "launcher.h"

#include <thread>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

//=============================================================================
// GLOBALS
//=============================================================================

static ToLinux  incoming;
static FromLinux outgoing;
static SessionInfo g_sessionInfo;   // the desktop session the handshake logged the viewer into

//=============================================================================
// SHUTDOWN
//=============================================================================

std::atomic<bool> g_running{true};
static std::atomic<int> s_stopSignal{0};   // the signal that stopped us, 0 if none

// A signal handler may only touch lock-free atomics and call async-signal-safe functions:
// no printf, no exit(). It sets the flag and main() does the rest.
static_assert(std::atomic<bool>::is_always_lock_free && std::atomic<int>::is_always_lock_free,
              "the signal handler needs lock-free atomics");

static void signalHandler(int signum) {
    s_stopSignal.store(signum);
    g_running.store(false);
}

void shutdownApplication() {
    g_running.store(false);
}

// SIGINT (Ctrl+C) and SIGTERM (systemctl stop) both shut down cleanly.
// - No SA_RESTART: a blocking call in the thread that takes the signal fails with EINTR at
//   once instead of carrying on. Every wait also has a timeout, so the flag is seen within
//   100 ms whichever thread took the signal.
// - SA_RESETHAND: a second Ctrl+C (or SIGTERM) gets the default action and ends the program
//   at once, should the clean shutdown hang.
static void installSignalHandlers() {
    struct sigaction sa = {};
    sa.sa_handler = signalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;
    sigaction(SIGINT,  &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}

static void printStopReason() {
    switch (s_stopSignal.load()) {
        case SIGINT:  printf("SIGINT received, shutting down.\n");  break;
        case SIGTERM: printf("SIGTERM received, shutting down.\n"); break;
        default:      printf("Shutting down.\n");                   break;
    }
}

// A capture or audio thread. done is set when its function returns: the main loop then knows
// it may start a new one (Windows can stop and restart capture), and shutdown knows what to join.
struct Worker {
    std::thread thread;
    std::atomic<bool> done{true};
};
static Worker s_captureWorker;
static Worker s_audioWorker;

// Starts fn on w unless w's thread is still running. Reaps a finished thread first.
static void startWorker(Worker& w, void (*fn)()) {
    if (!w.done.load()) return;
    if (w.thread.joinable()) w.thread.join();
    w.done.store(false);
    w.thread = std::thread([&w, fn] {
        fn();
        w.done.store(true);
    });
}

// The threads leave their loops once g_running is false: capture within one 100 ms frame
// wait, audio within its 1 s accept() timeout, or as soon as the audio bridge closes its socket.
static void joinWorker(Worker& w) {
    if (w.thread.joinable()) w.thread.join();
}

//=============================================================================
// TELEMETRY HELPERS
//=============================================================================

static void handleTelementry() {
    if (g_linuxState.front()->captureState == TS_IDLE &&
        g_config->toWin.displayPort != 0 &&
        g_winState.front()->captureCmd != KCMD_STOP) {
        startWorker(s_captureWorker, capture);
    }

    if (g_linuxState.front()->audioState == TS_IDLE &&
        g_config->toWin.audioPort != 0 &&
        g_winState.front()->captureCmd != KCMD_STOP) {
        startWorker(s_audioWorker, audioCapture);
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

static void printUsage(const char* prog) {
    printf("Usage: %s [--config FILE]\n"
           "  -c, --config FILE  settings file (default %s)\n"
           "  -h, --help         show this help\n",
           prog, DEFAULT_CONFIG_PATH);
}

int main(int argc, char** argv) {
    // Under systemd, stdout is a pipe to the journal, and stdio would hold printf output
    // back in 4 KB blocks. Send each line as soon as it is complete.
    setvbuf(stdout, nullptr, _IOLBF, 0);
    installSignalHandlers();

    const char* configPath = nullptr;   // nullptr: the default path
    for (int i = 1; i < argc; i++) {
        if ((!strcmp(argv[i], "-c") || !strcmp(argv[i], "--config")) && i + 1 < argc) {
            configPath = argv[++i];
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printUsage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown or incomplete option: %s\n", argv[i]);
            printUsage(argv[0]);
            return 2;
        }
    }

    if (!crypto::init()) {
        printf("ERROR: libsodium failed to start.\n");
        return 1;
    }

    udpServer tServer = InitConfig(configPath);
    InitThreadStructures();

    g_linuxState.back()->mainState = TS_RUNNING;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();

    printf("Init complete.\n");

    // --- Handshake: until a viewer logs in. Failed logins don't end it (handshake.cpp). ---
    // It loads the auth key first, so a missing, unsafe or old key fails now, not when
    // Windows first connects.
    HandshakeResult handshake = runHandshake(g_sessionInfo);
    if (handshake != HandshakeResult::Ok) {
        udpServerCleanUp(tServer);
        if (handshake == HandshakeResult::Stopped) {   // nothing else is running yet
            printStopReason();
            printf("Stopped.\n");
            return 0;
        }
        printf("Exiting with an error.\n");   // runHandshake printed why
        return 1;
    }

    printf("Session ready, XDG_RUNTIME_DIR=%s\n", g_sessionInfo.xdg_runtime.c_str());

    // Launch audio bridge as the logged-in user
    pid_t bridgePid = launchAudioBridge(g_sessionInfo.uid, g_sessionInfo.gid,
                                        g_sessionInfo.xdg_runtime.c_str(),
                                        g_sessionInfo.pulse_server.c_str());

    // --- Telemetry loop ---
    udpClient tClient = udpClientStart(IntToIp(g_config->winIp).c_str(),
                                       g_config->toWin.kbmRecvPort);

    struct timeval tv = { 0, 100000 };
    setsockopt(tServer.in, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    printf("Telemetry loop: recv port %u  send port %u\n",
           g_config->toWin.kbmSendPort, g_config->toWin.kbmRecvPort);

    // Per-direction telem counters — different stream_ids prevent nonce reuse with same key
    static uint64_t telemSendCounter = 0;  // Linux→Windows, stream_id=0
    // Windows→Linux packets with a lower counter are refused: a recorded packet played back
    // would press its keys and move the mouse again.
    uint64_t telemRecvNext = 0;
    int debugTick = 0;

    // Encrypted output buffer (stack — FromLinux is tiny)
    uint8_t enc_out[sizeof(FromLinux) + crypto::OVERHEAD];
    // Decrypted input buffer
    uint8_t dec_in[sizeof(ToLinux)];

    while (g_running) {
        if (udpServerGet(tServer)) {
            // Decrypt incoming ToLinux from Windows (stream_id=1 = Windows→Linux). Anything
            // else is dropped without a word: from another address, the wrong size, an old
            // counter, or not authentic (spoofed or corrupt).
            const uint8_t* pkt = reinterpret_cast<const uint8_t*>(tServer.buf);
            const size_t   len = (size_t)tServer.bytesReceived;
            uint64_t counter = 0;
            uint32_t stream = 0;
            if (ntohl(tServer.client.sin_addr.s_addr) == g_config->winIp &&
                len == sizeof(ToLinux) + crypto::OVERHEAD &&
                crypto::packet_nonce(pkt, len, counter, stream) &&
                stream == 1 && counter >= telemRecvNext &&
                crypto::decrypt_packet(g_sessionKeys.telemKey, pkt, len, dec_in) == sizeof(ToLinux)) {
                telemRecvNext = counter + 1;
                memcpy(&incoming, dec_in, sizeof(ToLinux));

                *g_winState.back() = incoming.winState;
                g_winState.swap();
                *g_winState.back() = *g_winState.front();

                Kbm(incoming.kbm);
                handleTelementry();
            }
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

    // --- Shutdown ---
    printStopReason();

    // The bridge first: the audio thread may be blocked reading the bridge's socket, and the
    // bridge exiting ends that read.
    stopAudioBridge(bridgePid);
    joinWorker(s_captureWorker);
    joinWorker(s_audioWorker);

    udpClientCleanup(tClient);
    udpServerCleanUp(tServer);
    // The audio thread removes the socket when it stops. This also covers a socket left by an
    // audio thread that never started or failed.
    unlink(AUDIO_SOCK);

    printf("Stopped.\n");
    return 0;
}
