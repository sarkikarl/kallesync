#pragma once
// Handshake wire protocol, version 2. Both sides include this. Nothing here is Linux or
// Windows specific, so shared/tests can run both sides of it in one process.
//
//  Linux (listens on handshakePortRec, 55070)       Windows viewer
//  ──────────────────────────────────────────       ──────────────
//                          ← HsHello                 sent up to 5 times, a second apart
//  HsChallenge →                                     challenge, Argon2id salt and cost from
//                                                    auth.key, Linux's one-time X25519 key
//                                                    auth key = Argon2id(password, salt, cost)
//                                                    handshake key: see derive_key() below
//                          ← HsResponse              challenge echo, viewer's one-time X25519
//                                                    key, Linux login + the viewer's ports,
//                                                    sealed with the handshake key
//  wrong password: HsNotice →                        in the clear: the viewer can't open
//                                                    anything sealed with the wrong key
//  HsSealed(status: logging in) →
//  PAM, desktop session, screen size; a sealed status now and then while that takes long
//  HsSealed(config) →                                session keys, Linux's screen size and
//                                                    telemetry port, or why the login failed
//
// Why it looks like this:
// - Only someone with the password can seal the login (checked by Linux) or open Linux's
//   replies (checked by the viewer), so each side knows the other has it.
// - The handshake key also depends on one-time X25519 keys. Someone who records a handshake
//   can't test password guesses against it offline, and someone who learns the password
//   later can't open recorded sessions. Someone who poses as the Linux machine can still get
//   one sealed reply to guess against: the viewer's Argon2id cost floor is what slows that.
// - The response echoes the challenge, so Linux knows its sender received the challenge.
//   Packets with a forged sender address never count as a login attempt, so they can't lock
//   the real viewer out.
// - Linux answers only the configured Windows IP (winIp), and the hello is at least as large
//   as any unsealed answer, so Linux never sends more than it was sent.
// - Every sealed message carries a counter. The viewer refuses a repeated or older one, and
//   one from another handshake doesn't open at all.
//
// Version 1 (until 2026-12) sent "KALLE\0\0\0" as the hello and answered with an HMAC. Its
// hello reads as version 0 here; Linux answers it with HN_WRONG_VERSION.

#include <cstdint>
#include <cstring>

#include "crypto.hpp"
#include "protocol.h"   // LoginRequest, LoginError

inline constexpr char    HS_MAGIC[5] = {'K', 'A', 'L', 'L', 'E'};
inline constexpr uint8_t HS_VERSION  = 2;

enum HsType : uint8_t {
    HS_HELLO     = 1,   // viewer → Linux, in the clear
    HS_CHALLENGE = 2,   // Linux → viewer, in the clear
    HS_RESPONSE  = 3,   // viewer → Linux, the login sealed
    HS_NOTICE    = 4,   // Linux → viewer, in the clear: refused before the password checked out
    HS_SEALED    = 5,   // Linux → viewer, sealed: status or config
};

// HsNotice::code
enum HsNoticeCode : uint8_t {
    HN_WRONG_PASSWORD = 1,   // the login wasn't sealed with the right password's key
    HN_LOCKED_OUT     = 2,   // too many failed logins from this address
    HN_WRONG_VERSION  = 3,   // the viewer speaks another handshake version
};

// HsServerMsg::kind
enum HsServerKind : uint8_t {
    HSM_STATUS = 1,   // still working: see status
    HSM_CONFIG = 2,   // the result: see config
};

// HsServerMsg::status
enum HsStatusCode : uint8_t {
    HSS_LOGGING_IN         = 1,   // the KalleSync password is right; checking the Linux login
    HSS_STARTING_SESSION   = 2,   // starting a desktop session through GDM
    HSS_WAITING_FOR_SCREEN = 3,   // kmscap has no screen size yet (monitor off?); still trying
};

namespace hs {
constexpr size_t   PUBLIC_KEY_SIZE = crypto_scalarmult_BYTES;        // 32, X25519
constexpr size_t   SECRET_KEY_SIZE = crypto_scalarmult_SCALARBYTES;  // 32
constexpr uint32_t STREAM_LOGIN    = 99;   // nonce stream: viewer → Linux, the sealed login
constexpr uint32_t STREAM_SERVER   = 98;   // nonce stream: Linux → viewer, status and config
}  // namespace hs

#pragma pack(push, 1)

// Starts every handshake packet, in the clear.
struct HsHeader {
    char    magic[5];   // HS_MAGIC
    uint8_t version;    // HS_VERSION
    uint8_t type;       // HsType
    uint8_t reserved;   // 0
};

// Viewer → Linux: "I want to log in".
struct HsHello {
    HsHeader h;
    uint8_t  padding[120];   // zeros: makes the hello larger than the answers below
};

// Linux → viewer.
struct HsChallenge {
    HsHeader          h;
    uint8_t           challenge[crypto::CHALLENGE_SIZE];   // random, one use, valid 30 s
    crypto::KdfParams kdf;                                 // salt and Argon2id cost from auth.key
    uint8_t           server_pk[hs::PUBLIC_KEY_SIZE];      // Linux's key for this handshake only
};

// What HsResponse seals.
struct HsLogin {
    LoginRequest creds;       // the Linux username and password, for PAM
    uint16_t     winKbmRecv;  // the viewer listens for telemetry here
    uint16_t     winAudio;    // ... for audio
    uint16_t     winDisplay;  // ... for frames
};

// Viewer → Linux.
struct HsResponse {
    HsHeader h;
    uint8_t  challenge[crypto::CHALLENGE_SIZE];         // echo of HsChallenge::challenge
    uint8_t  client_pk[hs::PUBLIC_KEY_SIZE];            // the viewer's key for this handshake only
    uint8_t  login[sizeof(HsLogin) + crypto::OVERHEAD]; // HsLogin sealed with the handshake key
};

// Linux → viewer, in the clear. Not authenticated: anyone on the network could forge one,
// but all a forgery can do is end a login attempt, which dropping packets does as well.
struct HsNotice {
    HsHeader h;
    uint8_t  code;            // HsNoticeCode
    uint8_t  attempts_left;   // HN_WRONG_PASSWORD: tries left before the lockout
    uint16_t retry_after_s;   // HN_LOCKED_OUT: seconds left in the lockout.
                              // HN_WRONG_PASSWORD: how long the lockout will last.
};

// The handshake's result, inside HsServerMsg.
struct HandshakeConfig {
    uint8_t             auth_ok;        // 1: the KalleSync password was right
    uint8_t             login_ok;       // 1: logged in, session ready
    uint8_t             login_error;    // LoginError when login_ok is 0
    uint8_t             attempts_left;  // LE_BAD_CREDS: tries left before the lockout
    uint16_t            retry_after_s;  // LE_BAD_CREDS: lockout length, or seconds left in it
                                        // when attempts_left is 0
    uint16_t            kbmSend;        // the viewer sends telemetry to this port on Linux
    uint16_t            linHeight;      // Linux screen size, for mouse scaling
    uint16_t            linWidth;
    crypto::SessionKeys keys;           // captureKey, telemKey, AudioKey
};

// What HsSealed seals. Every sealed message has this one size, status or config.
struct HsServerMsg {
    uint8_t         kind;           // HsServerKind
    uint8_t         status;         // HSM_STATUS: HsStatusCode
    uint16_t        seconds_left;   // HSM_STATUS: how much longer Linux keeps trying, 0 if open
    HandshakeConfig config;         // HSM_CONFIG
};

// Linux → viewer.
struct HsSealed {
    HsHeader h;
    uint8_t  box[sizeof(HsServerMsg) + crypto::OVERHEAD];   // HsServerMsg sealed with the handshake key
};

#pragma pack(pop)

// Sizes on the wire. If one of these fails, the struct changed: update both sides together.
static_assert(sizeof(HsHeader)        == 8,   "HsHeader wire size changed");
static_assert(sizeof(HsHello)         == 128, "HsHello wire size changed");
static_assert(sizeof(HsChallenge)     == 96,  "HsChallenge wire size changed");
static_assert(sizeof(HsLogin)         == 198, "HsLogin wire size changed");
static_assert(sizeof(HsResponse)      == 298, "HsResponse wire size changed");
static_assert(sizeof(HsNotice)        == 12,  "HsNotice wire size changed");
static_assert(sizeof(HandshakeConfig) == 108, "HandshakeConfig wire size changed");
static_assert(sizeof(HsServerMsg)     == 112, "HsServerMsg wire size changed");
static_assert(sizeof(HsSealed)        == 148, "HsSealed wire size changed");
// Linux answers a hello with a challenge or a notice: never more bytes than it got.
static_assert(sizeof(HsHello) >= sizeof(HsChallenge) && sizeof(HsHello) >= sizeof(HsNotice),
              "a hello must be at least as large as the answers to it");
static_assert(crypto_generichash_KEYBYTES_MIN <= crypto::KEY_SIZE &&
              crypto::KEY_SIZE <= crypto_generichash_KEYBYTES_MAX,
              "the auth key keys BLAKE2b");

namespace hs {

// A one-time X25519 key pair. Each side makes a new one for every handshake and wipes it
// (crypto::wipe) once the handshake key is derived.
struct Ephemeral {
    uint8_t sk[SECRET_KEY_SIZE];
    uint8_t pk[PUBLIC_KEY_SIZE];
};

inline void make_ephemeral(Ephemeral& e) {
    crypto::gen_random(e.sk, sizeof(e.sk));
    crypto_scalarmult_base(e.pk, e.sk);
}

inline HsHeader make_header(HsType type) {
    HsHeader h = {};
    memcpy(h.magic, HS_MAGIC, sizeof(h.magic));
    h.version = HS_VERSION;
    h.type = type;
    return h;
}

// Reads the header of a received packet. False if it isn't a KalleSync handshake packet.
// A packet with another h.version is still read: the caller decides what to do with it.
inline bool read_header(const uint8_t* packet, size_t len, HsHeader& h) {
    if (len < sizeof(HsHeader)) return false;
    memcpy(&h, packet, sizeof(h));
    return memcmp(h.magic, HS_MAGIC, sizeof(h.magic)) == 0;
}

inline HsHello make_hello() {
    HsHello hello = {};
    hello.h = make_header(HS_HELLO);
    return hello;
}

// Linux: a new challenge for one viewer, with server's public key.
inline HsChallenge make_challenge(const crypto::KdfParams& kdf, const Ephemeral& server) {
    HsChallenge c = {};
    c.h = make_header(HS_CHALLENGE);
    crypto::gen_challenge(c.challenge);
    c.kdf = kdf;
    memcpy(c.server_pk, server.pk, sizeof(c.server_pk));
    return c;
}

inline HsNotice make_notice(HsNoticeCode code, unsigned attempts_left, unsigned retry_after_s) {
    HsNotice n = {};
    n.h = make_header(HS_NOTICE);
    n.code = code;
    n.attempts_left = uint8_t(attempts_left > 255 ? 255 : attempts_left);
    n.retry_after_s = uint16_t(retry_after_s > 65535 ? 65535 : retry_after_s);
    return n;
}

namespace detail {

// key = BLAKE2b-256, keyed with the auth key, over a label, the challenge, the Argon2id
// parameters, both public keys and the X25519 secret they share. So the key is different for
// every handshake, and only someone with the auth key (the password) gets the right one.
inline bool derive_key(const uint8_t auth_key[crypto::KEY_SIZE], const HsChallenge& chall,
                       const uint8_t client_pk[PUBLIC_KEY_SIZE],
                       const uint8_t own_sk[SECRET_KEY_SIZE],
                       const uint8_t peer_pk[PUBLIC_KEY_SIZE], uint8_t key[crypto::KEY_SIZE]) {
    static const char label[] = "KalleSync handshake 2";
    uint8_t shared[crypto_scalarmult_BYTES];
    // Fails when peer_pk is one of the few points that make the shared secret all zeros.
    if (crypto_scalarmult(shared, own_sk, peer_pk) != 0) {
        crypto::wipe(shared, sizeof(shared));
        return false;
    }
    crypto_generichash_state st;
    crypto_generichash_init(&st, auth_key, crypto::KEY_SIZE, crypto::KEY_SIZE);
    crypto_generichash_update(&st, reinterpret_cast<const uint8_t*>(label), sizeof(label) - 1);
    crypto_generichash_update(&st, chall.challenge, sizeof(chall.challenge));
    crypto_generichash_update(&st, reinterpret_cast<const uint8_t*>(&chall.kdf), sizeof(chall.kdf));
    crypto_generichash_update(&st, chall.server_pk, sizeof(chall.server_pk));
    crypto_generichash_update(&st, client_pk, PUBLIC_KEY_SIZE);
    crypto_generichash_update(&st, shared, sizeof(shared));
    crypto_generichash_final(&st, key, crypto::KEY_SIZE);
    crypto::wipe(shared, sizeof(shared));
    crypto::wipe(&st, sizeof(st));
    return true;
}

}  // namespace detail

// Linux: the handshake key for a response, from auth.key's key, the challenge it sent, its
// one-time secret key and the viewer's public key. False if client_pk is unusable.
inline bool server_key(const uint8_t auth_key[crypto::KEY_SIZE], const HsChallenge& chall,
                       const uint8_t server_sk[SECRET_KEY_SIZE],
                       const uint8_t client_pk[PUBLIC_KEY_SIZE], uint8_t key[crypto::KEY_SIZE]) {
    return detail::derive_key(auth_key, chall, client_pk, server_sk, client_pk, key);
}

// Viewer: the same key, from the auth key derived from the password, the challenge and its
// own one-time key pair. False if the challenge's server_pk is unusable.
inline bool client_key(const uint8_t auth_key[crypto::KEY_SIZE], const HsChallenge& chall,
                       const Ephemeral& client, uint8_t key[crypto::KEY_SIZE]) {
    return detail::derive_key(auth_key, chall, client.pk, client.sk, chall.server_pk, key);
}

// Viewer: the response to chall, with login sealed under the handshake key.
inline HsResponse make_response(const HsChallenge& chall, const Ephemeral& client,
                                const uint8_t key[crypto::KEY_SIZE], const HsLogin& login) {
    HsResponse r = {};
    r.h = make_header(HS_RESPONSE);
    memcpy(r.challenge, chall.challenge, sizeof(r.challenge));
    memcpy(r.client_pk, client.pk, sizeof(r.client_pk));
    // One login per handshake key, so the counter can always be 0.
    crypto::encrypt_packet(key, 0, STREAM_LOGIN, reinterpret_cast<const uint8_t*>(&login),
                           sizeof(login), r.login);
    return r;
}

// Linux: opens the sealed login. False if it was sealed with another key (a wrong password)
// or changed on the way.
inline bool open_login(const uint8_t key[crypto::KEY_SIZE], const HsResponse& r, HsLogin& login) {
    uint64_t counter;
    uint32_t stream;
    if (!crypto::packet_nonce(r.login, sizeof(r.login), counter, stream) ||
        counter != 0 || stream != STREAM_LOGIN)
        return false;
    return crypto::decrypt_packet(key, r.login, sizeof(r.login),
                                  reinterpret_cast<uint8_t*>(&login)) == sizeof(login);
}

// Linux: seals a status or config message. counter starts at 0 for each handshake key and
// goes up by one per message.
inline HsSealed seal_server_msg(const uint8_t key[crypto::KEY_SIZE], uint64_t counter,
                                const HsServerMsg& msg) {
    HsSealed s;
    s.h = make_header(HS_SEALED);
    crypto::encrypt_packet(key, counter, STREAM_SERVER, reinterpret_cast<const uint8_t*>(&msg),
                           sizeof(msg), s.box);
    return s;
}

// Viewer: opens a received HS_SEALED packet. next_counter is the lowest counter still
// accepted; it goes up with each message opened, so a repeated or older one is refused.
// False if the packet is forged, damaged, from another handshake, or old.
inline bool open_server_msg(const uint8_t key[crypto::KEY_SIZE], const uint8_t* packet,
                            size_t len, uint64_t& next_counter, HsServerMsg& msg) {
    if (len != sizeof(HsSealed)) return false;
    const uint8_t* box = packet + sizeof(HsHeader);
    const size_t box_len = sizeof(HsSealed) - sizeof(HsHeader);
    uint64_t counter;
    uint32_t stream;
    if (!crypto::packet_nonce(box, box_len, counter, stream) || stream != STREAM_SERVER ||
        counter < next_counter)
        return false;
    HsServerMsg m;
    if (crypto::decrypt_packet(key, box, box_len, reinterpret_cast<uint8_t*>(&m)) != sizeof(m))
        return false;
    msg = m;
    crypto::wipe(&m, sizeof(m));
    next_counter = counter + 1;
    return true;
}

}  // namespace hs
