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
#include <cerrno>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include "getres.hpp"

//=============================================================================
// GLOBALS
//=============================================================================

static ToLinux  incoming;
static FromLinux outgoing;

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
// HANDSHAKE — 3-step auth + session key exchange
//=============================================================================

// Reads the key from g_config->authKeyPath (default /etc/kallesync/auth.key). Like sshd
// with its host keys, it refuses a key file other users can read or write.
static bool loadAuthKey(crypto::AuthKeyFile& key) {
    const char* path = g_config->authKeyPath.c_str();
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        printf("ERROR: can't open auth key %s (%s). Create it with: sudo ./install.sh\n",
               path, strerror(errno));
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        printf("ERROR: auth key %s is not a regular file.\n", path);
        close(fd);
        return false;
    }
    if (st.st_mode & (S_IRWXG | S_IRWXO)) {
        printf("ERROR: auth key %s is open to other users (mode %03o). Fix with: sudo chmod 600 %s\n",
               path, (unsigned)(st.st_mode & 0777), path);
        close(fd);
        return false;
    }
    // One byte more than a key, so a longer file shows up as the wrong size.
    uint8_t buf[sizeof(crypto::AuthKeyFile) + 1];
    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    bool ok = n == (ssize_t)sizeof(key);
    if (ok) {
        memcpy(&key, buf, sizeof(key));
        ok = crypto::auth_key_file_ok(key);
    }
    explicit_bzero(buf, sizeof(buf));
    if (n == (ssize_t)crypto::KEY_SIZE) {
        printf("ERROR: auth key %s is in the old format (unsalted SHA-256), which this version "
               "refuses. Make a new one: sudo kallesync-setup-auth (the password can stay the "
               "same), and update the Windows viewer too.\n", path);
        return false;
    }
    if (!ok) {
        printf("ERROR: auth key %s is corrupt or from another KalleSync version. "
               "Make a new one: sudo kallesync-setup-auth\n", path);
        return false;
    }
    return true;
}

static SessionInfo g_sessionInfo;


// Step 4 goes out encrypted with the auth key. Random counter so the nonce never repeats.
static void sendConfig(const HandshakeConfig& cfg, const uint8_t* key, udpClient& client) {
    uint8_t out[sizeof(HandshakeConfig) + crypto::OVERHEAD];
    uint64_t counter;
    crypto::gen_random(reinterpret_cast<uint8_t*>(&counter), sizeof(counter));
    size_t n = crypto::encrypt_packet(key, counter, 98,
                                      reinterpret_cast<const uint8_t*>(&cfg), sizeof(cfg), out);
    udpSend(reinterpret_cast<const char*>(out), n, client);
}

static bool handshakeInner(udpServer& server, udpClient& client, const crypto::AuthKeyFile& auth);

// Loads the auth key, runs the handshake, and wipes the key on every exit path.
static bool handshake(udpServer& server, udpClient& client) {
    crypto::AuthKeyFile auth;
    if (!loadAuthKey(auth)) return false;
    bool ok = handshakeInner(server, client, auth);
    explicit_bzero(&auth, sizeof(auth));
    return ok;
}

static bool handshakeInner(udpServer& server, udpClient& client, const crypto::AuthKeyFile& auth) {
    const uint8_t* auth_key = auth.key;

    printf("Waiting for Windows hello on port %u...\n", g_config->handshakePortRec);

    // Step 1: Wait for "KALLE\0\0\0" hello from Windows
    // (the socket has a 100 ms receive timeout, so a stop request is seen while waiting)
    while (!udpServerGet(server)) {
        if (!g_running) return false;
        usleep(1000);
    }
    if (server.bytesReceived < KALLE_HELLO_LEN ||
        memcmp(server.buf, KALLE_HELLO, KALLE_HELLO_LEN) != 0) {
        printf("Handshake: unexpected hello packet — aborting\n");
        return false;
    }

    // Step 2: Send challenge, with the salt and Argon2id cost Windows derives the key with
    HandshakeChallenge chall;
    crypto::gen_challenge(chall.challenge);
    chall.kdf = auth.kdf;
    udpSend(reinterpret_cast<const char*>(&chall), sizeof(chall), client);

    // Step 3: Receive HMAC response + encrypted credentials + Windows' listen ports
    while (!udpServerGet(server)) {
        if (!g_running) return false;
        usleep(1000);
    }
    if (server.bytesReceived < (int)sizeof(HandshakeResponse)) {
        printf("Handshake: response too short\n");
        return false;
    }
    HandshakeResponse resp;
    memcpy(&resp, server.buf, sizeof(resp));

    // Step 4: Verify HMAC
    if (!crypto::verify_response(auth_key, chall.challenge, resp.response)) {
        printf("Handshake: authentication FAILED — wrong password, a Windows viewer older than "
               "this backend, or a spoofed connection\n");
        HandshakeConfig reject = {};
        reject.auth_ok = 0;
        reject.login_ok = 0;
        sendConfig(reject, auth_key, client);
        return false;
    }

    printf("Handshake: HMAC verified — decrypting login credentials...\n");

    // Windows picked these ports; Linux sends to them
    setWinPorts(resp.winKbmRecv, resp.winAudio, resp.winDisplay);

    // Step 5: Decrypt login credentials from the response
    g_sessionKeys = crypto::gen_session_keys();

    HandshakeConfig cfg = {};
    cfg.auth_ok = 1;
    cfg.kbmSend  = g_config->toWin.kbmSendPort;
    cfg.keys     = g_sessionKeys;

    if (resp.login_enc_len > sizeof(resp.login_enc)) {
        printf("Handshake: bad login length\n");
        cfg.login_ok = 0;
        cfg.login_error = LE_BAD_CREDS;
        sendConfig(cfg, auth_key, client);
        return false;
    }

    uint8_t login_dec[sizeof(LoginRequest)];
    size_t login_dec_len = crypto::decrypt_packet(
        auth_key,
        resp.login_enc, resp.login_enc_len,
        login_dec);

    if (login_dec_len != sizeof(LoginRequest)) {
        printf("Handshake: failed to decrypt login credentials\n");
        cfg.login_ok = 0;
        cfg.login_error = LE_BAD_CREDS;
        sendConfig(cfg, auth_key, client);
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
        sendConfig(cfg, auth_key, client);
        return false;
    }
    explicit_bzero(req.password, sizeof(req.password));

    // Step 7: Find or create user session
    // A stop request ends waitForSession early. Windows then gets a "session failed" reply
    // instead of waiting out its 90 s timeout.
    if (waitForSession(req.username, g_sessionInfo, 3)) {
        printf("Handshake: existing session detected\n");
    } else {
        if (!g_running) {   // stopping: don't restart GDM
            cfg.login_ok = 0;
            cfg.login_error = LE_SESSION_FAIL;
            sendConfig(cfg, auth_key, client);
            return false;
        }
        printf("Handshake: no session — starting GDM autologin...\n");
        if (!gdmStartSession(req.username)) {
            cfg.login_ok = 0;
            cfg.login_error = LE_SESSION_FAIL;
            sendConfig(cfg, auth_key, client);
            return false;
        }
        if (!waitForSession(req.username, g_sessionInfo, 60)) {
            gdmCleanupAutologin();
            cfg.login_ok = 0;
            cfg.login_error = g_running ? LE_TIMEOUT : LE_SESSION_FAIL;
            sendConfig(cfg, auth_key, client);
            return false;
        }
        gdmCleanupAutologin();
    }

    applySessionEnv(g_sessionInfo);

    // Size of the monitor capture streams, asked from kmscap now that the session's display is
    // up (autologin can change the mode). Windows scales the mouse to it.
    uint16_t w = 1920, h = 1080;   // fallback
    if (!getScreenSize(w, h)){
        printf("Handshake: couldn't read screen size, using 1920x1080\n");
        std::cout << "do you want to continure?(y/n)\n";
        char c;
        std::cin >> c;
        if(c != 'y'){
            exit(1);
        }
    }
    cfg.linWidth  = w;
    cfg.linHeight = h;

    // Pointer range must match the size Windows will scale the mouse to.
    // Created now, not on the first mouse packet, because creation blocks for ~1s.
    initInputDevice(w, h);

    cfg.login_ok = 1;
    cfg.login_error = LE_NONE;

    // Step 8: Send encrypted config with session keys + login success
    sendConfig(cfg, auth_key, client);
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

    // Fail now if the auth key is missing, unsafe or old, not when Windows first connects.
    {
        crypto::AuthKeyFile key;
        bool ok = loadAuthKey(key);
        explicit_bzero(&key, sizeof(key));
        if (!ok) return 1;
    }
    InitThreadStructures();

    g_linuxState.back()->mainState = TS_RUNNING;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();

    printf("Init complete.\n");

    // --- Handshake (blocking until Windows connects and authenticates) ---
    udpServer handshakeServer = udpServerStart("any", g_config->handshakePortRec, 1024);
    udpClient handshakeClient = udpClientStart(IntToIp(g_config->winIp).c_str(),
                                               g_config->handshakePortSend);
    struct timeval hsTimeout = { 0, 100000 };   // wake up to check g_running
    setsockopt(handshakeServer.in, SOL_SOCKET, SO_RCVTIMEO, &hsTimeout, sizeof(hsTimeout));

    bool handshakeOk = handshake(handshakeServer, handshakeClient);

    // Done with handshake ports
    udpServerCleanUp(handshakeServer);
    udpClientCleanup(handshakeClient);

    if (!handshakeOk) {
        if (!g_running) {   // stopped while waiting for Windows: nothing else is running yet
            printStopReason();
            udpServerCleanUp(tServer);
            printf("Stopped.\n");
            return 0;
        }
        printf("Handshake failed — exiting.\n");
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
    int debugTick = 0;

    // Encrypted output buffer (stack — FromLinux is tiny)
    uint8_t enc_out[sizeof(FromLinux) + crypto::OVERHEAD];
    // Decrypted input buffer
    uint8_t dec_in[sizeof(ToLinux)];

    while (g_running) {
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
