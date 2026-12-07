// KalleSync Linux backend: logging the Windows viewer in. The wire protocol, and why it looks
// the way it does, is in shared/crypto/handshake.hpp.
//
// Linux listens on handshakePortRec and answers only winIp, on handshakePortSend.
// - A bad packet or a failed login doesn't end the wait (TODO 015): Linux keeps listening
//   until a viewer logs in or the program is stopped.
// - Packets from any other address are ignored.
// - Two failed logins from an address within 5 minutes lock it out for 5 minutes
//   (LoginLimiter). It is told so, and its packets get nothing else until the time is up.
// - A challenge is valid for 30 s and for one response. A response that doesn't echo the
//   current challenge is ignored and doesn't count as a failed login: its sender never got
//   the challenge.
// - After the login, kmscap gets up to 5 minutes to report the screen size (TODO 012).
//   Without one the backend tells the viewer and exits with an error.

#include "handshake.h"
#include "Controls.h"
#include "config.h"
#include "getres.hpp"
#include "loginLimiter.h"
#include "main.h"
#include "retry.h"
#include "threadStructures.h"
#include "udpClient.h"
#include "udpServer.h"
#include "crypto/handshake.hpp"
#include "kmscapture/kmscapture.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto CHALLENGE_LIFETIME = std::chrono::seconds(30);
constexpr auto SCREEN_WAIT        = std::chrono::minutes(5);
constexpr auto SCREEN_RETRY       = std::chrono::seconds(1);
constexpr auto SCREEN_STATUS      = std::chrono::seconds(10);   // to the viewer, while waiting
constexpr auto LOG_EVERY          = std::chrono::seconds(10);   // see QuietLog
constexpr int  SESSION_WAIT_S     = 60;                         // GDM autologin

const int LOCKOUT_S = int(LoginLimiter::LOCKOUT.count());

// Prints at most one line every LOG_EVERY and counts the ones it skips. For lines about
// packets anyone can send: a flood of packets must not flood the journal.
class QuietLog {
public:
    __attribute__((format(printf, 2, 3))) void print(const char* fmt, ...) {
        const Clock::time_point now = Clock::now();
        if (printed_ && now - last_ < LOG_EVERY) {
            skipped_++;
            return;
        }
        if (skipped_) printf("Handshake: (%u similar lines not shown in the last %lld s)\n",
                             skipped_, (long long)std::chrono::duration_cast<std::chrono::seconds>(now - last_).count());
        va_list args;
        va_start(args, fmt);
        vprintf(fmt, args);
        va_end(args);
        last_ = now;
        printed_ = true;
        skipped_ = 0;
    }

private:
    Clock::time_point last_;
    bool              printed_ = false;
    unsigned          skipped_ = 0;
};

// Reads the key from g_config->authKeyPath (default /etc/kallesync/auth.key). Like sshd
// with its host keys, it refuses a key file other users can read or write.
bool loadAuthKey(crypto::AuthKeyFile& key) {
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

// The challenge waiting for its response. Linux answers only winIp, so there is at most one.
struct Pending {
    bool              active = false;
    Clock::time_point sent;
    HsChallenge       msg;
    hs::Ephemeral     eph;

    void clear() {
        crypto::wipe(&eph, sizeof(eph));
        active = false;
    }
};

void sendNotice(udpClient& to, HsNoticeCode code, int attemptsLeft, int retryAfterS) {
    const HsNotice n = hs::make_notice(code, unsigned(attemptsLeft), unsigned(retryAfterS));
    udpSend(reinterpret_cast<const char*>(&n), sizeof(n), to);
}

// Status and config messages to a viewer whose login opened, sealed with that handshake's key.
class SealedReplies {
public:
    SealedReplies(udpClient& to, const uint8_t key[crypto::KEY_SIZE]) : to_(to) {
        memcpy(key_, key, sizeof(key_));
    }
    ~SealedReplies() { crypto::wipe(key_, sizeof(key_)); }
    SealedReplies(const SealedReplies&) = delete;
    SealedReplies& operator=(const SealedReplies&) = delete;

    void status(HsStatusCode code, int secondsLeft = 0) {
        HsServerMsg m = {};
        m.kind = HSM_STATUS;
        m.status = code;
        m.seconds_left = uint16_t(secondsLeft < 0 ? 0 : secondsLeft > 65535 ? 65535 : secondsLeft);
        send(m);
    }
    void config(const HandshakeConfig& cfg) {
        HsServerMsg m = {};
        m.kind = HSM_CONFIG;
        m.config = cfg;
        send(m);
        crypto::wipe(&m, sizeof(m));
    }

private:
    void send(const HsServerMsg& m) {
        const HsSealed s = hs::seal_server_msg(key_, counter_++, m);
        udpSend(reinterpret_cast<const char*>(&s), sizeof(s), to_);
    }

    udpClient& to_;
    uint8_t    key_[crypto::KEY_SIZE];
    uint64_t   counter_ = 0;
};

// The username as it may go into the journal: printable ASCII only.
std::string printable(const char* s) {
    std::string out;
    for (; *s; s++) out += (*s >= 0x20 && *s < 0x7f) ? *s : '?';
    return out;
}

std::string attemptsText(int left) {
    if (left > 0)
        return std::to_string(left) + (left == 1 ? " attempt" : " attempts") +
               " left before a " + std::to_string(LOCKOUT_S / 60) + "-minute lockout.";
    return "Too many failed logins: locked out for " + std::to_string(LOCKOUT_S / 60) + " minutes.";
}

enum class Login { Ok, Failed, Stopped, Fatal };

// Logs in the viewer whose response echoed the current challenge: checks both passwords,
// finds or starts the desktop session, waits for the screen size and sends the session keys.
// Failed: tell the viewer and keep waiting for another login. Fatal: exit with an error.
Login logIn(const HsResponse& resp, Pending& pending, const crypto::AuthKeyFile& auth,
            LoginLimiter& limiter, uint32_t from, udpClient& to, SessionInfo& session) {
    const std::string ip = IntToIp(from);

    // 1. The KalleSync password: only the right one gives the key the login was sealed with.
    uint8_t key[crypto::KEY_SIZE];
    HsLogin req;
    const bool opened = hs::server_key(auth.key, pending.msg, pending.eph.sk, resp.client_pk, key) &&
                        hs::open_login(key, resp, req);
    pending.clear();   // one response per challenge
    if (!opened) {
        crypto::wipe(key, sizeof(key));
        const int left = limiter.fail(from, Clock::now());
        printf("Handshake: %s sent a login sealed with the wrong KalleSync password. %s\n",
               ip.c_str(), attemptsText(left).c_str());
        if (left > 0) sendNotice(to, HN_WRONG_PASSWORD, left, LOCKOUT_S);
        else          sendNotice(to, HN_LOCKED_OUT, 0, LOCKOUT_S);
        return Login::Failed;
    }
    SealedReplies reply(to, key);
    crypto::wipe(key, sizeof(key));
    reply.status(HSS_LOGGING_IN);   // also tells the viewer its response arrived

    req.creds.username[sizeof(req.creds.username) - 1] = '\0';
    req.creds.password[sizeof(req.creds.password) - 1] = '\0';
    const std::string user = printable(req.creds.username);

    HandshakeConfig cfg = {};
    cfg.auth_ok = 1;

    // 2. The Linux login, through PAM.
    printf("Handshake: KalleSync password OK from %s, checking Linux user '%s' with PAM...\n",
           ip.c_str(), user.c_str());
    const bool pamOk = pamAuthenticate(req.creds.username, req.creds.password);
    crypto::wipe(req.creds.password, sizeof(req.creds.password));
    if (!pamOk) {
        const int left = limiter.fail(from, Clock::now());
        printf("Handshake: PAM refused the login for '%s'. %s\n", user.c_str(),
               attemptsText(left).c_str());
        cfg.login_error = LE_BAD_CREDS;
        cfg.attempts_left = uint8_t(left);
        cfg.retry_after_s = uint16_t(LOCKOUT_S);
        reply.config(cfg);
        return Login::Failed;
    }
    limiter.succeed(from);

    // 3. The user's desktop session: find it, or start one through GDM autologin. A stop
    // request ends waitForSession early, and the viewer then hears why.
    if (waitForSession(req.creds.username, session, 3)) {
        printf("Handshake: existing session detected\n");
    } else {
        if (!g_running) {   // stopping: don't restart GDM
            cfg.login_error = LE_SESSION_FAIL;
            reply.config(cfg);
            return Login::Stopped;
        }
        printf("Handshake: no session — starting GDM autologin...\n");
        reply.status(HSS_STARTING_SESSION, SESSION_WAIT_S);
        if (!gdmStartSession(req.creds.username)) {
            cfg.login_error = LE_SESSION_FAIL;
            reply.config(cfg);
            return Login::Failed;
        }
        const bool up = waitForSession(req.creds.username, session, SESSION_WAIT_S);
        gdmCleanupAutologin();
        if (!up) {
            cfg.login_error = g_running ? LE_TIMEOUT : LE_SESSION_FAIL;
            reply.config(cfg);
            return g_running ? Login::Failed : Login::Stopped;
        }
    }
    applySessionEnv(session);

    // 4. The size of the monitor capture streams, asked from kmscap now that the session's
    // display is up. Windows scales the mouse to it. kmscap can be without one for a while
    // (monitor off, autologin still setting the mode), so ask again every second, for up to
    // 5 minutes, until it has one. The viewer gets a status every 10 s meanwhile.
    uint16_t w = 0, h = 0;
    int tries = 0, reports = 0;
    const Clock::time_point askedAt = Clock::now();
    const RetryResult got = retryFor(
        SCREEN_WAIT, SCREEN_RETRY, SCREEN_STATUS,
        [&] { return getScreenSize(w, h, tries++ > 0); },
        [] { return g_running.load(); },
        [&](std::chrono::milliseconds left) {
            const int s = int(std::chrono::ceil<std::chrono::seconds>(left).count());
            reply.status(HSS_WAITING_FOR_SCREEN, s);
            if (reports++ % 3 == 0)   // every 30 s
                printf("Handshake: no screen size from kmscap yet; asking again every second "
                       "for %d:%02d more\n", s / 60, s % 60);
        });
    if (got == RetryResult::Stopped) {
        cfg.login_error = LE_SESSION_FAIL;
        reply.config(cfg);
        return Login::Stopped;
    }
    if (got == RetryResult::TimedOut) {
        printf("ERROR: kmscap gave no screen size for %d minutes (last error: %s). Is the "
               "monitor on? Check with: sudo kmscap --check\n",
               int(std::chrono::duration_cast<std::chrono::minutes>(SCREEN_WAIT).count()),
               kmscapture::last_error().c_str());
        cfg.login_error = LE_NO_SCREEN;
        reply.config(cfg);
        return Login::Fatal;
    }
    if (tries > 1)
        printf("Handshake: got the screen size after %lld s\n",
               (long long)std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - askedAt).count());

    // Pointer range must match the size Windows will scale the mouse to.
    // Created now, not on the first mouse packet, because creation blocks for ~1s.
    initInputDevice(w, h);

    // 5. Session keys and the viewer's ports: the session can start.
    g_sessionKeys = crypto::gen_session_keys();
    setWinPorts(req.winKbmRecv, req.winAudio, req.winDisplay);
    crypto::wipe(&req, sizeof(req));

    cfg.login_ok    = 1;
    cfg.login_error = LE_NONE;
    cfg.kbmSend     = g_config->toWin.kbmSendPort;
    cfg.linWidth    = w;
    cfg.linHeight   = h;
    cfg.keys        = g_sessionKeys;
    reply.config(cfg);
    crypto::wipe(&cfg, sizeof(cfg));
    printf("Handshake complete — authenticated, logged in, session keys active.\n");
    return Login::Ok;
}

}  // namespace

HandshakeResult runHandshake(SessionInfo& session) {
    crypto::AuthKeyFile auth;
    if (!loadAuthKey(auth)) return HandshakeResult::Failed;

    udpServer server = udpServerStart("any", g_config->handshakePortRec, 1024);
    if (server.in == INVALID_SOCKET) {
        printf("ERROR: can't listen on UDP port %u for the viewer. Is another kallesync running?\n",
               g_config->handshakePortRec);
        crypto::wipe(&auth, sizeof(auth));
        return HandshakeResult::Failed;
    }
    // Wake up every 100 ms to see a stop request and to expire the challenge.
    struct timeval tick = { 0, 100000 };
    setsockopt(server.in, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof(tick));
    const uint32_t winIp = g_config->winIp;
    udpClient to = udpClientStart(IntToIp(winIp).c_str(), g_config->handshakePortSend);

    printf("Waiting for the Windows viewer (%s) on UDP port %u...\n",
           IntToIp(winIp).c_str(), g_config->handshakePortRec);

    LoginLimiter limiter;
    Pending pending;
    QuietLog otherHosts, junk, wrongVersion, lockedOut, staleResponse;
    HandshakeResult result = HandshakeResult::Stopped;

    while (g_running) {
        if (pending.active && Clock::now() - pending.sent > CHALLENGE_LIFETIME) pending.clear();
        if (!udpServerGet(server)) continue;   // nothing within 100 ms, or a signal

        const uint32_t from = ntohl(server.client.sin_addr.s_addr);
        const uint8_t* pkt  = reinterpret_cast<const uint8_t*>(server.buf);
        const size_t   len  = size_t(server.bytesReceived);
        const std::string ip = IntToIp(from);

        if (from != winIp) {
            otherHosts.print("Handshake: ignored a packet from %s: only winIp (%s in %s) may log in\n",
                             ip.c_str(), IntToIp(winIp).c_str(), g_config->configPath.c_str());
            continue;
        }
        HsHeader h;
        if (!hs::read_header(pkt, len, h)) {
            junk.print("Handshake: ignored %zu bytes from %s: not a KalleSync handshake packet\n",
                       len, ip.c_str());
            continue;
        }
        if (h.version != HS_VERSION) {
            wrongVersion.print("Handshake: the viewer at %s speaks handshake version %u, this backend "
                               "%u. Update both sides.\n", ip.c_str(), h.version, HS_VERSION);
            sendNotice(to, HN_WRONG_VERSION, 0, 0);
            continue;
        }
        const int locked = limiter.lockedFor(from, Clock::now());
        if (locked > 0) {
            lockedOut.print("Handshake: refused %s: locked out for %d s more after failed logins\n",
                            ip.c_str(), locked);
            sendNotice(to, HN_LOCKED_OUT, 0, locked);
            continue;
        }

        if (h.type == HS_HELLO && len >= sizeof(HsHello)) {
            if (!pending.active) {
                hs::make_ephemeral(pending.eph);
                pending.msg = hs::make_challenge(auth.kdf, pending.eph);
                pending.sent = Clock::now();
                pending.active = true;
                printf("Handshake: hello from %s, challenge sent\n", ip.c_str());
            }
            // The viewer repeats its hello until it hears back: same challenge each time.
            udpSend(reinterpret_cast<const char*>(&pending.msg), sizeof(pending.msg), to);
        } else if (h.type == HS_RESPONSE && len == sizeof(HsResponse)) {
            HsResponse resp;
            memcpy(&resp, pkt, sizeof(resp));
            if (!pending.active ||
                sodium_memcmp(resp.challenge, pending.msg.challenge, sizeof(resp.challenge)) != 0) {
                staleResponse.print("Handshake: ignored a response from %s to an old or unknown "
                                    "challenge\n", ip.c_str());
                continue;
            }
            const Login r = logIn(resp, pending, auth, limiter, from, to, session);
            crypto::wipe(&resp, sizeof(resp));
            if (r == Login::Ok) {
                result = HandshakeResult::Ok;
                break;
            }
            if (r == Login::Stopped) break;
            if (r == Login::Fatal) {
                result = HandshakeResult::Failed;
                break;
            }
            printf("Waiting for the Windows viewer again...\n");
        } else {
            junk.print("Handshake: ignored a handshake packet of type %u (%zu bytes) from %s\n",
                       h.type, len, ip.c_str());
        }
    }

    pending.clear();
    crypto::wipe(&auth, sizeof(auth));
    udpServerCleanUp(server);
    udpClientCleanup(to);
    return result;
}
