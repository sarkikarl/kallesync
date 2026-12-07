#include "temp.h"
#include "udpServer.h"
#include "udpClient.h"
#include "protocol.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <string>

// The viewer's side of the handshake. The protocol, and why it looks the way it does, is in
// shared/crypto/handshake.hpp. Every wait has a time limit, and only packets from the Linux
// machine's address count.

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::seconds;

constexpr int  HELLO_TRIES       = 5;            // a hello a second until Linux answers
constexpr auto HELLO_WAIT        = seconds(1);
constexpr auto REPLY_WAIT        = seconds(90);  // for Linux's next message: PAM and starting a
                                                 // desktop session take up to a minute
constexpr int  RESPONSE_RESENDS  = 3;            // the response again if Linux doesn't confirm it
constexpr auto RESPONSE_RESEND   = seconds(2);
constexpr auto SCREEN_PRINT_EVERY = seconds(30);

// Waits for the next packet from the Linux machine; packets from other addresses are skipped.
// The socket's 200 ms receive timeout bounds each wait. False once `until` has passed.
bool receiveFrom(udpServer& server, const in_addr& from, Clock::time_point until) {
    while (Clock::now() < until) {
        if (udpServerGet(server) && server.client.sin_addr.s_addr == from.s_addr) return true;
    }
    return false;
}

// "45 s", "5 min", "4 min 10 s"
std::string duration(unsigned s) {
    char buf[32];
    if (s < 60)           snprintf(buf, sizeof(buf), "%u s", s);
    else if (s % 60 == 0) snprintf(buf, sizeof(buf), "%u min", s / 60);
    else                  snprintf(buf, sizeof(buf), "%u min %u s", s / 60, s % 60);
    return buf;
}

// "1 attempt left before a 5 min lockout."
void printAttemptsLeft(unsigned left, unsigned lockoutS) {
    printf("%u attempt%s left before a %s lockout.\n", left, left == 1 ? "" : "s",
           duration(lockoutS).c_str());
}

void explainNotice(const HsNotice& n) {
    switch (n.code) {
    case HN_WRONG_PASSWORD:
        printf("Handshake: wrong KalleSync password. ");
        printAttemptsLeft(n.attempts_left, n.retry_after_s);
        break;
    case HN_LOCKED_OUT:
        printf("Handshake: too many failed logins from this computer. Linux refuses it for "
               "another %s.\n", duration(n.retry_after_s).c_str());
        break;
    case HN_WRONG_VERSION:
        printf("Handshake: the Linux backend speaks another handshake version than this viewer. "
               "Update both sides.\n");
        break;
    default:
        printf("Handshake: Linux refused the login (notice %u).\n", n.code);
        break;
    }
}

void explainLoginError(const HandshakeConfig& c) {
    switch (c.login_error) {
    case LE_BAD_CREDS:
        if (c.attempts_left > 0) {
            printf("Handshake: login failed: wrong Linux username or password. ");
            printAttemptsLeft(c.attempts_left, c.retry_after_s);
        } else {
            printf("Handshake: login failed: wrong Linux username or password, too many times. "
                   "Linux refuses this computer for %s.\n", duration(c.retry_after_s).c_str());
        }
        break;
    case LE_SESSION_FAIL:
        printf("Handshake: login failed: Linux couldn't start a desktop session, or it is shutting down.\n");
        break;
    case LE_TIMEOUT:
        printf("Handshake: login failed: the desktop session didn't start within a minute.\n");
        break;
    case LE_NO_SCREEN:
        printf("Handshake: Linux couldn't read its screen size for 5 minutes (is the monitor on?). "
               "The backend has exited with an error; its service starts it again.\n");
        break;
    default:
        printf("Handshake: login failed (error %u).\n", c.login_error);
        break;
    }
}

}  // namespace

HandshakeConfig tempHandshake(const char* ip,
    uint16_t sendPort,
    uint16_t recvPort,
    const char* authPassword,
    const char* username,
    const char* password,
    uint16_t kbmRecv,
    uint16_t audio,
    uint16_t display) {
    HandshakeConfig result = {};   // auth_ok = 0 until proven otherwise

    in_addr linuxAddr = {};
    if (inet_pton(AF_INET, ip, &linuxAddr) != 1) {
        printf("Handshake: '%s' is not an IPv4 address\n", ip);
        return result;
    }
    udpServer server = udpServerStart("any", recvPort, 1024);
    if (server.in == INVALID_SOCKET) {
        printf("Handshake: can't bind port %u — is another KalleSync running?\n", recvPort);
        return result;
    }
    DWORD tick_ms = 200;   // so no wait below can hang
    setsockopt(server.in, SOL_SOCKET, SO_RCVTIMEO,
        reinterpret_cast<const char*>(&tick_ms), sizeof(tick_ms));
    udpClient client = udpClientStart(ip, sendPort);

    auto finish = [&]() {
        udpServerCleanUp(server);
        udpClientCleanup(client);
        return result;
    };

    // Step 1: hello, until Linux sends its challenge (or refuses)
    const HsHello hello = hs::make_hello();
    HsChallenge chall = {};
    bool haveChallenge = false, refused = false;
    for (int i = 0; i < HELLO_TRIES && !haveChallenge && !refused; i++) {
        udpSend(reinterpret_cast<const char*>(&hello), sizeof(hello), client);
        const Clock::time_point until = Clock::now() + HELLO_WAIT;
        while (!haveChallenge && !refused && receiveFrom(server, linuxAddr, until)) {
            const uint8_t* pkt = reinterpret_cast<const uint8_t*>(server.buf);
            const size_t len = (size_t)server.bytesReceived;
            HsHeader h;
            if (!hs::read_header(pkt, len, h)) continue;
            if (h.version != HS_VERSION) {
                printf("Handshake: Linux answered with handshake version %u, this viewer speaks %u. "
                       "Update both sides.\n", h.version, HS_VERSION);
                refused = true;
            } else if (h.type == HS_NOTICE && len == sizeof(HsNotice)) {
                HsNotice n;
                memcpy(&n, pkt, sizeof(n));
                explainNotice(n);
                refused = true;
            } else if (h.type == HS_CHALLENGE && len == sizeof(HsChallenge)) {
                memcpy(&chall, pkt, sizeof(chall));
                haveChallenge = true;
            }
        }
    }
    if (!haveChallenge) {
        if (!refused)
            printf("Handshake: no answer from %s on UDP port %u. Is kallesync running there and up "
                   "to date, and is winIp in its /etc/kallesync/kallesync.conf this computer's "
                   "address? It ignores every other address.\n", ip, sendPort);
        return finish();
    }

    // Step 2: the keys. A cost outside the limits is refused: too low lets a fake server guess
    // the password offline from our reply, too high could exhaust memory.
    if (!crypto::kdf_params_ok(chall.kdf)) {
        printf("Handshake: server asked for an Argon2id cost this viewer refuses "
               "(%u passes, %u MiB) — not connecting\n",
               chall.kdf.opslimit, chall.kdf.memlimit >> 20);
        return finish();
    }
    uint8_t auth_key[crypto::KEY_SIZE];
    if (!crypto::derive_auth_key(authPassword, chall.kdf, auth_key)) {
        printf("Handshake: Argon2id failed — not enough memory (it needs %u MiB)\n",
               chall.kdf.memlimit >> 20);
        crypto::wipe(auth_key, sizeof(auth_key));
        return finish();
    }
    hs::Ephemeral eph;
    hs::make_ephemeral(eph);
    uint8_t key[crypto::KEY_SIZE];   // this handshake's key
    const bool keyOk = hs::client_key(auth_key, chall, eph, key);
    crypto::wipe(auth_key, sizeof(auth_key));   // the handshake key does the rest
    if (!keyOk) {
        printf("Handshake: Linux sent an unusable key, not connecting\n");
        crypto::wipe(&eph, sizeof(eph));
        crypto::wipe(key, sizeof(key));
        return finish();
    }

    // Step 3: the response: challenge echo, our public key, and the Linux login plus our
    // listen ports, sealed with the handshake key
    HsLogin login = {};
    strncpy_s(login.creds.username, username, sizeof(login.creds.username) - 1);
    strncpy_s(login.creds.password, password, sizeof(login.creds.password) - 1);
    login.winKbmRecv = kbmRecv;
    login.winAudio = audio;
    login.winDisplay = display;
    HsResponse resp = hs::make_response(chall, eph, key, login);
    crypto::wipe(&login, sizeof(login));
    crypto::wipe(&eph, sizeof(eph));

    udpSend(reinterpret_cast<const char*>(&resp), sizeof(resp), client);
    printf("Handshake: password and Linux login sent, waiting for Linux...\n");

    // Step 4: Linux's answer: a notice in the clear (wrong password, locked out), or sealed
    // messages: status while it works, then the config. The response goes out again if Linux
    // doesn't confirm it (a lost packet).
    Clock::time_point deadline = Clock::now() + REPLY_WAIT;
    Clock::time_point resendAt = Clock::now() + RESPONSE_RESEND;
    Clock::time_point screenPrinted = {};
    int resends = 0;
    bool heard = false, done = false;
    uint64_t nextCounter = 0;
    uint8_t lastStatus = 0;
    while (!done) {
        const Clock::time_point now = Clock::now();
        if (now >= deadline) {
            printf("Handshake: no reply from Linux within %d s\n",
                   (int)std::chrono::duration_cast<seconds>(REPLY_WAIT).count());
            break;
        }
        const bool mayResend = !heard && resends < RESPONSE_RESENDS;
        if (mayResend && now >= resendAt) {
            udpSend(reinterpret_cast<const char*>(&resp), sizeof(resp), client);
            resends++;
            resendAt = now + RESPONSE_RESEND;
            continue;
        }
        if (!receiveFrom(server, linuxAddr, mayResend ? (std::min)(deadline, resendAt) : deadline))
            continue;

        const uint8_t* pkt = reinterpret_cast<const uint8_t*>(server.buf);
        const size_t len = (size_t)server.bytesReceived;
        HsHeader h;
        if (!hs::read_header(pkt, len, h) || h.version != HS_VERSION) continue;
        if (h.type == HS_NOTICE && len == sizeof(HsNotice) && !heard) {
            // Notices are in the clear. Once Linux has answered with a sealed message it sends
            // none, so one arriving then is forged and ignored.
            HsNotice n;
            memcpy(&n, pkt, sizeof(n));
            explainNotice(n);
            done = true;
        } else if (h.type == HS_SEALED) {
            HsServerMsg msg = {};
            if (!hs::open_server_msg(key, pkt, len, nextCounter, msg)) continue;   // forged, old or repeated
            heard = true;
            deadline = Clock::now() + REPLY_WAIT;
            if (msg.kind == HSM_CONFIG) {
                result = msg.config;
                done = true;
            } else if (msg.kind == HSM_STATUS) {
                const Clock::time_point t = Clock::now();
                if (msg.status == HSS_LOGGING_IN && lastStatus != msg.status) {
                    printf("Linux: KalleSync password OK, checking the Linux login...\n");
                } else if (msg.status == HSS_STARTING_SESSION && lastStatus != msg.status) {
                    printf("Linux: starting a desktop session (up to %u s)...\n", msg.seconds_left);
                } else if (msg.status == HSS_WAITING_FOR_SCREEN &&
                           (lastStatus != msg.status || t - screenPrinted >= SCREEN_PRINT_EVERY)) {
                    printf("Linux: no screen size yet (monitor off?), still trying for %s...\n",
                           duration(msg.seconds_left).c_str());
                    screenPrinted = t;
                }
                lastStatus = msg.status;
            }
            crypto::wipe(&msg, sizeof(msg));
        }
        // A challenge here is a late copy, answered already.
    }
    crypto::wipe(key, sizeof(key));
    crypto::wipe(&resp, sizeof(resp));

    if (done && result.auth_ok) {
        if (result.login_ok) printf("Handshake: authenticated + logged in successfully.\n");
        else                 explainLoginError(result);
    }
    return finish();
}
