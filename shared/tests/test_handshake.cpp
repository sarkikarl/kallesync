// Tests for the handshake (crypto/handshake.hpp): both sides in one process, plus vectors
// from an independent implementation (Python: cryptography's X25519 and ChaCha20-Poly1305,
// hashlib's BLAKE2b), so the wire format is checked against something other than libsodium.

#include "crypto/handshake.hpp"

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

Bytes seq(uint8_t first, size_t n) {
    Bytes b(n);
    for (size_t i = 0; i < n; i++) b[i] = uint8_t(first + i);
    return b;
}

Bytes bytes(const uint8_t* p, size_t n) { return Bytes(p, p + n); }

// ---- Vectors from Python ----------------------------------------------------------------
// auth key 00..1f, challenge 20..3f, salt 40..4f with 2 passes / 64 MiB,
// Linux's secret key 64..83, the viewer's c8..e7.

const Bytes kServerPk = {
    0x7d, 0x9c, 0x24, 0x31, 0x65, 0x39, 0x82, 0x5c, 0x18, 0x96, 0xe5, 0x7f, 0x28, 0x19, 0x77, 0x46,
    0x79, 0x3c, 0xe6, 0x0c, 0xbe, 0xe3, 0xad, 0x47, 0xda, 0x9d, 0x07, 0xb8, 0x5f, 0xa5, 0x5e, 0x2a};

const Bytes kClientPk = {
    0x4d, 0x5b, 0xab, 0x89, 0xb0, 0x73, 0x3d, 0x9d, 0x8d, 0xce, 0xcf, 0x04, 0xf3, 0x21, 0xc9, 0x0b,
    0x76, 0x1b, 0x77, 0x65, 0xa6, 0xbd, 0xb2, 0xbd, 0xdb, 0xfa, 0xd3, 0xe7, 0xab, 0xdf, 0x1f, 0x66};

// BLAKE2b-256 keyed with the auth key over "KalleSync handshake 2", the challenge, the KDF
// parameters, both public keys and the X25519 shared secret.
const Bytes kHandshakeKey = {
    0x37, 0xd5, 0x70, 0x47, 0x73, 0x6e, 0x70, 0x4c, 0x89, 0xab, 0x7f, 0x82, 0x28, 0x7d, 0x69, 0xab,
    0x7f, 0x54, 0x45, 0xab, 0x13, 0x3a, 0x45, 0x86, 0x8b, 0xde, 0x2f, 0x31, 0x89, 0xd0, 0x97, 0x1d};

// HsLogin {"alice", "correct horse", ports 49152, 49153, 49154} sealed with kHandshakeKey:
// counter 0, stream 99.
const Bytes kSealedLogin = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x63, 0x00, 0x00, 0x00, 0x2d, 0xbb, 0xb9, 0x56,
    0x20, 0x52, 0xe6, 0xc1, 0xba, 0xe7, 0x80, 0x9f, 0xda, 0xdf, 0x05, 0x31, 0xa1, 0x0f, 0x66, 0x9d,
    0xdb, 0x14, 0x1c, 0xe4, 0x50, 0x18, 0x5e, 0x4e, 0xe2, 0x90, 0xcf, 0x52, 0xac, 0x6f, 0xd7, 0xed,
    0xac, 0xda, 0x36, 0x5f, 0x39, 0xef, 0x5e, 0x70, 0x6d, 0x83, 0x04, 0x78, 0x5f, 0x9d, 0x57, 0x4d,
    0x5d, 0xd5, 0xca, 0x64, 0xbb, 0xae, 0x72, 0x54, 0xcb, 0x04, 0xd6, 0xb8, 0x20, 0xe7, 0x5a, 0xcf,
    0x64, 0xa7, 0x96, 0x57, 0x57, 0x8d, 0xbb, 0xa0, 0x1b, 0x60, 0x26, 0x40, 0x0c, 0x2b, 0x16, 0xe4,
    0x89, 0x42, 0xb7, 0x52, 0x01, 0xb2, 0xd0, 0xb3, 0x0f, 0xc9, 0x49, 0xa6, 0x1b, 0xd2, 0x11, 0x88,
    0x29, 0x1e, 0x7f, 0x3f, 0xd1, 0x93, 0xbf, 0xb8, 0x25, 0xf6, 0x9f, 0x41, 0x4f, 0x37, 0x0d, 0xce,
    0x7f, 0xf7, 0x8f, 0x21, 0xd2, 0x1d, 0xa3, 0x5d, 0x07, 0x57, 0x9a, 0x8d, 0xb8, 0x97, 0xd0, 0x69,
    0xd6, 0xf7, 0x76, 0x89, 0x91, 0xc7, 0xbf, 0xe2, 0xa2, 0x1f, 0xc2, 0x37, 0x18, 0xee, 0x3b, 0x13,
    0xd4, 0x34, 0x24, 0xc6, 0xaf, 0xd6, 0xb4, 0xef, 0xb7, 0x53, 0x86, 0x86, 0x78, 0x18, 0xa4, 0x7b,
    0x16, 0x42, 0xda, 0x09, 0xe2, 0xd7, 0xc3, 0x59, 0x0e, 0x4c, 0x79, 0x45, 0x95, 0xd8, 0x63, 0x64,
    0xfd, 0x6b, 0x65, 0x01, 0x32, 0xbc, 0x7a, 0xa9, 0xa2, 0x1a, 0xca, 0xd3, 0xe2, 0x94, 0xdc, 0x5e,
    0x46, 0x90, 0xe7, 0x8a, 0x6e, 0x0e, 0xe4, 0x00, 0x89, 0xcf, 0x42, 0x9d, 0x5d, 0xa6, 0x53, 0xd7,
    0x88, 0x25};

hs::Ephemeral fixedEphemeral(uint8_t first) {
    hs::Ephemeral e;
    Bytes sk = seq(first, hs::SECRET_KEY_SIZE);
    memcpy(e.sk, sk.data(), sk.size());
    crypto_scalarmult_base(e.pk, e.sk);
    return e;
}

HsChallenge fixedChallenge(const hs::Ephemeral& server) {
    crypto::KdfParams kdf{};
    Bytes salt = seq(0x40, crypto::SALT_SIZE);
    memcpy(kdf.salt, salt.data(), salt.size());
    kdf.opslimit = 2;
    kdf.memlimit = 64u << 20;
    HsChallenge c = hs::make_challenge(kdf, server);
    Bytes challenge = seq(0x20, crypto::CHALLENGE_SIZE);
    memcpy(c.challenge, challenge.data(), challenge.size());
    return c;
}

HsLogin makeLogin(const char* user, const char* password) {
    HsLogin l = {};
    strncpy(l.creds.username, user, sizeof(l.creds.username) - 1);
    strncpy(l.creds.password, password, sizeof(l.creds.password) - 1);
    l.winKbmRecv = 49152;
    l.winAudio   = 49153;
    l.winDisplay = 49154;
    return l;
}

HsServerMsg statusMsg(HsStatusCode code, uint16_t left) {
    HsServerMsg m = {};
    m.kind = HSM_STATUS;
    m.status = code;
    m.seconds_left = left;
    return m;
}

// One handshake run through both sides: Linux has an auth.key, the viewer a password.
struct HandshakeRun {
    crypto::AuthKeyFile file;
    hs::Ephemeral       server, client;
    HsChallenge         chall;
    uint8_t             clientKey[crypto::KEY_SIZE];   // the viewer's handshake key
    HsResponse          resp;

    HandshakeRun(const char* linuxPassword, const char* viewerPassword) {
        EXPECT_TRUE(crypto::make_auth_key_file(linuxPassword, file));
        hs::make_ephemeral(server);
        chall = hs::make_challenge(file.kdf, server);
        // The viewer:
        uint8_t authKey[crypto::KEY_SIZE];
        EXPECT_TRUE(crypto::derive_auth_key(viewerPassword, chall.kdf, authKey));
        hs::make_ephemeral(client);
        EXPECT_TRUE(hs::client_key(authKey, chall, client, clientKey));
        resp = hs::make_response(chall, client, clientKey, makeLogin("bob", "hunter2"));
    }

    // Linux's handshake key for the response.
    bool serverKey(uint8_t key[crypto::KEY_SIZE]) const {
        return hs::server_key(file.key, chall, server.sk, resp.client_pk, key);
    }
};

// ---- Key derivation -----------------------------------------------------------------------

TEST(HandshakeKey, MatchesIndependentImplementation) {
    const hs::Ephemeral server = fixedEphemeral(100), client = fixedEphemeral(200);
    EXPECT_EQ(bytes(server.pk, sizeof(server.pk)), kServerPk);
    EXPECT_EQ(bytes(client.pk, sizeof(client.pk)), kClientPk);
    const HsChallenge chall = fixedChallenge(server);
    const Bytes authKey = seq(0, crypto::KEY_SIZE);

    uint8_t key[crypto::KEY_SIZE];
    ASSERT_TRUE(hs::server_key(authKey.data(), chall, server.sk, client.pk, key));
    EXPECT_EQ(bytes(key, sizeof(key)), kHandshakeKey);
    ASSERT_TRUE(hs::client_key(authKey.data(), chall, client, key));
    EXPECT_EQ(bytes(key, sizeof(key)), kHandshakeKey);
}

TEST(HandshakeKey, OpensLoginSealedByIndependentImplementation) {
    HsResponse resp = {};
    ASSERT_EQ(kSealedLogin.size(), sizeof(resp.login));
    memcpy(resp.login, kSealedLogin.data(), kSealedLogin.size());
    HsLogin login;
    ASSERT_TRUE(hs::open_login(kHandshakeKey.data(), resp, login));
    EXPECT_STREQ(login.creds.username, "alice");
    EXPECT_STREQ(login.creds.password, "correct horse");
    EXPECT_EQ(login.winKbmRecv, 49152);
    EXPECT_EQ(login.winAudio, 49153);
    EXPECT_EQ(login.winDisplay, 49154);

    // ... and make_response seals the same bytes.
    const hs::Ephemeral server = fixedEphemeral(100), client = fixedEphemeral(200);
    const HsResponse mine = hs::make_response(fixedChallenge(server), client, kHandshakeKey.data(),
                                              makeLogin("alice", "correct horse"));
    EXPECT_EQ(bytes(mine.login, sizeof(mine.login)), kSealedLogin);
}

TEST(HandshakeKey, DependsOnEveryInput) {
    const hs::Ephemeral server = fixedEphemeral(100), client = fixedEphemeral(200);
    const HsChallenge chall = fixedChallenge(server);
    const Bytes authKey = seq(0, crypto::KEY_SIZE);
    uint8_t base[crypto::KEY_SIZE], other[crypto::KEY_SIZE];
    ASSERT_TRUE(hs::server_key(authKey.data(), chall, server.sk, client.pk, base));

    Bytes otherAuth = authKey;
    otherAuth[5] ^= 1;
    ASSERT_TRUE(hs::server_key(otherAuth.data(), chall, server.sk, client.pk, other));
    EXPECT_NE(memcmp(base, other, sizeof(base)), 0) << "auth key";

    HsChallenge c = chall;
    c.challenge[0] ^= 1;
    ASSERT_TRUE(hs::server_key(authKey.data(), c, server.sk, client.pk, other));
    EXPECT_NE(memcmp(base, other, sizeof(base)), 0) << "challenge";

    c = chall;
    c.kdf.opslimit = 3;
    ASSERT_TRUE(hs::server_key(authKey.data(), c, server.sk, client.pk, other));
    EXPECT_NE(memcmp(base, other, sizeof(base)), 0) << "KDF parameters";

    const hs::Ephemeral client2 = fixedEphemeral(50);
    ASSERT_TRUE(hs::server_key(authKey.data(), chall, server.sk, client2.pk, other));
    EXPECT_NE(memcmp(base, other, sizeof(base)), 0) << "viewer's key";

    const hs::Ephemeral server2 = fixedEphemeral(150);
    c = fixedChallenge(server2);
    ASSERT_TRUE(hs::server_key(authKey.data(), c, server2.sk, client.pk, other));
    EXPECT_NE(memcmp(base, other, sizeof(base)), 0) << "Linux's key";
}

TEST(HandshakeKey, RefusesUnusableX25519Keys) {
    const hs::Ephemeral server = fixedEphemeral(100), client = fixedEphemeral(200);
    const Bytes authKey = seq(0, crypto::KEY_SIZE);
    uint8_t key[crypto::KEY_SIZE];

    // 0 and 1 are points of small order: the shared secret would be all zeros, the same for
    // every secret key.
    for (uint8_t bad : {0, 1}) {
        uint8_t pk[hs::PUBLIC_KEY_SIZE] = {};
        pk[0] = bad;
        HsChallenge chall = fixedChallenge(server);
        EXPECT_FALSE(hs::server_key(authKey.data(), chall, server.sk, pk, key)) << int(bad);
        memcpy(chall.server_pk, pk, sizeof(pk));
        EXPECT_FALSE(hs::client_key(authKey.data(), chall, client, key)) << int(bad);
    }
}

// ---- Both sides ---------------------------------------------------------------------------

TEST(Handshake, BothSidesAgree) {
    HandshakeRun run("hunter2", "hunter2");
    uint8_t key[crypto::KEY_SIZE];
    ASSERT_TRUE(run.serverKey(key));
    EXPECT_EQ(memcmp(key, run.clientKey, sizeof(key)), 0);

    HsLogin login;
    ASSERT_TRUE(hs::open_login(key, run.resp, login));
    EXPECT_STREQ(login.creds.username, "bob");
    EXPECT_STREQ(login.creds.password, "hunter2");
    EXPECT_EQ(memcmp(run.resp.challenge, run.chall.challenge, sizeof(run.chall.challenge)), 0);

    // Linux answers: a status, then the config.
    HsServerMsg cfgMsg = {};
    cfgMsg.kind = HSM_CONFIG;
    cfgMsg.config.auth_ok = 1;
    cfgMsg.config.login_ok = 1;
    cfgMsg.config.linWidth = 2560;
    cfgMsg.config.linHeight = 1440;
    cfgMsg.config.keys = crypto::gen_session_keys();
    const HsSealed status = hs::seal_server_msg(key, 0, statusMsg(HSS_LOGGING_IN, 0));
    const HsSealed config = hs::seal_server_msg(key, 1, cfgMsg);

    uint64_t next = 0;
    HsServerMsg got;
    ASSERT_TRUE(hs::open_server_msg(run.clientKey, reinterpret_cast<const uint8_t*>(&status),
                                    sizeof(status), next, got));
    EXPECT_EQ(got.kind, HSM_STATUS);
    EXPECT_EQ(got.status, HSS_LOGGING_IN);
    ASSERT_TRUE(hs::open_server_msg(run.clientKey, reinterpret_cast<const uint8_t*>(&config),
                                    sizeof(config), next, got));
    EXPECT_EQ(got.kind, HSM_CONFIG);
    EXPECT_EQ(got.config.linWidth, 2560);
    EXPECT_EQ(got.config.linHeight, 1440);
    EXPECT_EQ(memcmp(&got.config.keys, &cfgMsg.config.keys, sizeof(cfgMsg.config.keys)), 0);
    EXPECT_EQ(next, 2u);
}

TEST(Handshake, WrongPasswordOpensNothing) {
    HandshakeRun run("hunter2", "hunter3");
    uint8_t key[crypto::KEY_SIZE];
    ASSERT_TRUE(run.serverKey(key));
    EXPECT_NE(memcmp(key, run.clientKey, sizeof(key)), 0);

    HsLogin login;
    EXPECT_FALSE(hs::open_login(key, run.resp, login));   // Linux can't open the login...

    // ... and the viewer can't open what Linux seals.
    const HsSealed s = hs::seal_server_msg(key, 0, statusMsg(HSS_LOGGING_IN, 0));
    uint64_t next = 0;
    HsServerMsg got;
    EXPECT_FALSE(hs::open_server_msg(run.clientKey, reinterpret_cast<const uint8_t*>(&s), sizeof(s),
                                     next, got));
    EXPECT_EQ(next, 0u);
}

TEST(Handshake, ChangedResponseIsRefused) {
    HandshakeRun run("hunter2", "hunter2");
    uint8_t key[crypto::KEY_SIZE];
    ASSERT_TRUE(run.serverKey(key));
    HsLogin login;
    for (size_t i = 0; i < sizeof(run.resp.login); i++) {
        for (int bit = 0; bit < 8; bit++) {
            HsResponse bad = run.resp;
            bad.login[i] ^= uint8_t(1u << bit);
            EXPECT_FALSE(hs::open_login(key, bad, login)) << "byte " << i << " bit " << bit;
        }
    }
    // Another public key gives Linux another key, which doesn't open the login.
    HsResponse bad = run.resp;
    bad.client_pk[3] ^= 1;
    if (hs::server_key(run.file.key, run.chall, run.server.sk, bad.client_pk, key)) {
        EXPECT_FALSE(hs::open_login(key, bad, login));
    }
}

TEST(Handshake, LoginWithAnotherCounterOrStreamIsRefused) {
    HandshakeRun run("hunter2", "hunter2");
    uint8_t key[crypto::KEY_SIZE];
    ASSERT_TRUE(run.serverKey(key));
    const HsLogin original = makeLogin("bob", "hunter2");
    HsLogin login;
    for (auto [counter, stream] : {std::pair<uint64_t, uint32_t>{1, hs::STREAM_LOGIN},
                                   {0, hs::STREAM_SERVER}}) {
        HsResponse r = run.resp;
        crypto::encrypt_packet(key, counter, stream, reinterpret_cast<const uint8_t*>(&original),
                               sizeof(original), r.login);
        EXPECT_FALSE(hs::open_login(key, r, login)) << counter << "/" << stream;
    }
}

TEST(Handshake, ServerMessagesOnlyOnceAndInOrder) {
    HandshakeRun run("hunter2", "hunter2");
    uint8_t key[crypto::KEY_SIZE];
    ASSERT_TRUE(run.serverKey(key));
    auto sealed = [&](uint64_t counter) { return hs::seal_server_msg(key, counter, statusMsg(HSS_WAITING_FOR_SCREEN, 42)); };
    auto open = [&](const HsSealed& s, uint64_t& next) {
        HsServerMsg got;
        return hs::open_server_msg(run.clientKey, reinterpret_cast<const uint8_t*>(&s), sizeof(s), next, got);
    };

    uint64_t next = 0;
    const HsSealed first = sealed(0), third = sealed(2), second = sealed(1);
    EXPECT_TRUE(open(first, next));
    EXPECT_FALSE(open(first, next)) << "repeated";
    EXPECT_TRUE(open(third, next));
    EXPECT_FALSE(open(second, next)) << "older than one already opened";
    EXPECT_EQ(next, 3u);

    // Wrong length, or sealed for the other direction.
    HsServerMsg got;
    EXPECT_FALSE(hs::open_server_msg(run.clientKey, reinterpret_cast<const uint8_t*>(&first),
                                     sizeof(first) - 1, next, got));
    HsSealed wrongStream = sealed(5);
    const HsServerMsg m = statusMsg(HSS_LOGGING_IN, 0);
    crypto::encrypt_packet(key, 5, hs::STREAM_LOGIN, reinterpret_cast<const uint8_t*>(&m), sizeof(m),
                           wrongStream.box);
    EXPECT_FALSE(open(wrongStream, next));
}

TEST(Handshake, MessageFromAnotherHandshakeDoesNotOpen) {
    HandshakeRun earlier("hunter2", "hunter2"), now("hunter2", "hunter2");
    uint8_t earlierKey[crypto::KEY_SIZE];
    ASSERT_TRUE(earlier.serverKey(earlierKey));
    HsServerMsg cfg = {};
    cfg.kind = HSM_CONFIG;
    cfg.config.login_ok = 1;
    const HsSealed recorded = hs::seal_server_msg(earlierKey, 7, cfg);
    uint64_t next = 0;
    HsServerMsg got;
    EXPECT_FALSE(hs::open_server_msg(now.clientKey, reinterpret_cast<const uint8_t*>(&recorded),
                                     sizeof(recorded), next, got));
}

// ---- Headers ------------------------------------------------------------------------------

TEST(HandshakeHeader, ReadsVersionsAndRefusesOtherPackets) {
    HsHeader h;
    const uint8_t version1Hello[] = {'K', 'A', 'L', 'L', 'E', 0, 0, 0};   // the first viewers
    ASSERT_TRUE(hs::read_header(version1Hello, sizeof(version1Hello), h));
    EXPECT_EQ(h.version, 0);
    EXPECT_FALSE(hs::read_header(version1Hello, sizeof(version1Hello) - 1, h)) << "too short";
    const uint8_t other[] = {'K', 'A', 'L', 'L', 'X', 2, 1, 0};
    EXPECT_FALSE(hs::read_header(other, sizeof(other), h));

    const HsHello hello = hs::make_hello();
    ASSERT_TRUE(hs::read_header(reinterpret_cast<const uint8_t*>(&hello), sizeof(hello), h));
    EXPECT_EQ(h.version, HS_VERSION);
    EXPECT_EQ(h.type, HS_HELLO);
    EXPECT_EQ(bytes(hello.padding, sizeof(hello.padding)), Bytes(sizeof(hello.padding), 0));
}

TEST(HandshakeHeader, NoticeClampsItsNumbers) {
    const HsNotice n = hs::make_notice(HN_LOCKED_OUT, 1000, 100000);
    EXPECT_EQ(n.h.type, HS_NOTICE);
    EXPECT_EQ(n.code, HN_LOCKED_OUT);
    EXPECT_EQ(n.attempts_left, 255);
    EXPECT_EQ(n.retry_after_s, 65535);
}

TEST(HandshakeHeader, ChallengesAreFresh) {
    const hs::Ephemeral server = fixedEphemeral(100);
    crypto::KdfParams kdf{};
    const HsChallenge a = hs::make_challenge(kdf, server), b = hs::make_challenge(kdf, server);
    EXPECT_NE(memcmp(a.challenge, b.challenge, sizeof(a.challenge)), 0);
    hs::Ephemeral e1, e2;
    hs::make_ephemeral(e1);
    hs::make_ephemeral(e2);
    EXPECT_NE(memcmp(e1.pk, e2.pk, sizeof(e1.pk)), 0);
}

}  // namespace
