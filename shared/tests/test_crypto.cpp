// Tests for shared/crypto: the packet AEAD, the handshake HMAC, the Argon2id auth key and
// the auth.key format. The known-answer vectors come from OpenSSL (Python's cryptography
// package), not from libsodium, so they check KalleSync's wire format against an
// independent implementation.

#include "crypto/crypto.hpp"
#include "crypto/handshake.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

class SodiumEnvironment : public ::testing::Environment {
public:
    void SetUp() override { ASSERT_TRUE(crypto::init()); }
};
[[maybe_unused]] const auto* const g_sodium =
    ::testing::AddGlobalTestEnvironment(new SodiumEnvironment);

using Bytes = std::vector<uint8_t>;

Bytes seq(uint8_t first, size_t n) {
    Bytes b(n);
    for (size_t i = 0; i < n; i++) b[i] = uint8_t(first + i);
    return b;
}

Bytes encrypt(const Bytes& key, uint64_t counter, uint32_t stream, const Bytes& in) {
    Bytes out(in.size() + crypto::OVERHEAD);
    EXPECT_EQ(crypto::encrypt_packet(key.data(), counter, stream, in.data(), in.size(), out.data()),
              out.size());
    return out;
}

// Decrypts pkt into out; false if decrypt_packet rejects it. decrypt_packet returns 0 both
// for a rejected packet and for an empty message, so the tests decrypt non-empty ones only.
bool decrypt(const Bytes& key, const Bytes& pkt, Bytes& out) {
    if (pkt.size() <= crypto::OVERHEAD) return false;
    out.assign(pkt.size() - crypto::OVERHEAD, 0);
    return crypto::decrypt_packet(key.data(), pkt.data(), pkt.size(), out.data()) == out.size();
}

const Bytes kAeadKey = seq(0x80, 32);
constexpr uint64_t kCounter = 0x0123456789abcdefULL;
constexpr uint32_t kStream  = 2;
const std::string kSunscreen =
    "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the "
    "future, sunscreen would be it.";

// [nonce:12][ciphertext:114][tag:16] for kSunscreen, from OpenSSL's ChaCha20-Poly1305.
const Bytes kSunscreenPacket = {
    0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x02, 0x00, 0x00, 0x00, 0xc1, 0xf7, 0xdd, 0xf3,
    0x55, 0xd8, 0x76, 0x21, 0x37, 0xb8, 0xd7, 0x52, 0x8e, 0x41, 0x78, 0xf4, 0x7f, 0xda, 0x6e, 0x32,
    0xfd, 0xc7, 0x0e, 0x34, 0x16, 0x09, 0xf4, 0x28, 0x12, 0x9f, 0xb9, 0xb8, 0xc8, 0xd2, 0xb4, 0x7c,
    0xd9, 0x19, 0xb7, 0x46, 0x54, 0x9e, 0xb6, 0xfa, 0xe4, 0xab, 0x89, 0x5d, 0xfb, 0x1f, 0xa1, 0x55,
    0x15, 0x05, 0x89, 0xf4, 0x25, 0x07, 0xae, 0xe1, 0xe3, 0x6c, 0x8c, 0xfa, 0xf9, 0xc3, 0x70, 0x7d,
    0x73, 0x42, 0xa0, 0x87, 0x3e, 0x6d, 0xd0, 0xc1, 0x7c, 0xee, 0xc0, 0x06, 0x89, 0x89, 0x61, 0x2f,
    0x2d, 0xf0, 0xe7, 0x4b, 0xed, 0xfc, 0xa5, 0x0a, 0xcf, 0xe2, 0xbe, 0xdc, 0x62, 0xde, 0x9f, 0xc6,
    0xf8, 0x17, 0x3e, 0x52, 0x48, 0x47, 0x61, 0x23, 0x67, 0x35, 0xfa, 0x71, 0x48, 0x0e, 0xd9, 0x19,
    0xe4, 0x49, 0x39, 0x37, 0xb1, 0xf1, 0xc7, 0xf4, 0x53, 0x1c, 0x3d, 0x4e, 0x57, 0xf7};

// The same key and nonce with an empty message: nonce + tag only.
const Bytes kEmptyPacket = {
    0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x02, 0x00, 0x00, 0x00, 0x71, 0x4c, 0xf0, 0xf4,
    0xd7, 0x7e, 0x91, 0x21, 0x57, 0x5b, 0x5f, 0x82, 0x7a, 0x8d, 0x31, 0xdd};

crypto::KdfParams testKdf() {
    crypto::KdfParams kdf{};
    Bytes salt = seq(0, crypto::SALT_SIZE);
    memcpy(kdf.salt, salt.data(), salt.size());
    kdf.opslimit = crypto::KDF_OPSLIMIT_MIN;
    kdf.memlimit = crypto::KDF_MEMLIMIT_MIN;
    return kdf;
}

// ---- Packets ------------------------------------------------------------------------------

TEST(Packet, MatchesIndependentChaCha20Poly1305) {
    Bytes pt(kSunscreen.begin(), kSunscreen.end());
    EXPECT_EQ(encrypt(kAeadKey, kCounter, kStream, pt), kSunscreenPacket);
    EXPECT_EQ(encrypt(kAeadKey, kCounter, kStream, {}), kEmptyPacket);

    Bytes out;
    ASSERT_TRUE(decrypt(kAeadKey, kSunscreenPacket, out));
    EXPECT_EQ(out, pt);
}

TEST(Packet, NonceIsCounterThenStreamLittleEndian) {
    Bytes pkt = encrypt(kAeadKey, kCounter, kStream, seq(0, 10));
    Bytes want = {0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x02, 0x00, 0x00, 0x00};
    EXPECT_EQ(Bytes(pkt.begin(), pkt.begin() + crypto::NONCE_SIZE), want);
}

TEST(Packet, RoundTripsEverySizeAroundBlockEdges) {
    Bytes key(crypto::KEY_SIZE);
    crypto::gen_random(key.data(), key.size());
    for (size_t len = 1; len <= 300; len++) {
        Bytes pt(len);
        crypto::gen_random(pt.data(), len);
        Bytes out;
        ASSERT_TRUE(decrypt(key, encrypt(key, len, 7, pt), out)) << "len " << len;
        ASSERT_EQ(out, pt) << "len " << len;
    }
}

TEST(Packet, RejectsAnyFlippedBit) {
    Bytes pt = seq(1, 40);
    Bytes pkt = encrypt(kAeadKey, 5, 1, pt);
    for (size_t i = 0; i < pkt.size(); i++) {
        for (int bit = 0; bit < 8; bit++) {
            Bytes bad = pkt;
            bad[i] ^= uint8_t(1u << bit);
            Bytes out;
            EXPECT_FALSE(decrypt(kAeadKey, bad, out)) << "byte " << i << " bit " << bit;
        }
    }
}

TEST(Packet, RejectsWrongKeyAndShortPackets) {
    Bytes pkt = encrypt(kAeadKey, 5, 1, seq(1, 40));
    Bytes other = kAeadKey;
    other[0] ^= 1;
    Bytes out;
    EXPECT_FALSE(decrypt(other, pkt, out));

    uint8_t sink[1];
    for (size_t len = 0; len < crypto::OVERHEAD; len++)
        EXPECT_EQ(crypto::decrypt_packet(kAeadKey.data(), pkt.data(), len, sink), 0u);
}

// ---- Handshake HMAC ---------------------------------------------------------------------

TEST(Handshake, ResponseIsHmacSha256OfChallenge) {
    Bytes key = seq(0, crypto::KEY_SIZE), challenge = seq(32, crypto::CHALLENGE_SIZE);
    const Bytes want = {
        0x62, 0x21, 0x5d, 0xe7, 0xbd, 0xdc, 0xea, 0x7e, 0x2c, 0x40, 0x47, 0xff, 0x6b, 0xb9, 0x4f, 0x8d,
        0x18, 0x26, 0x2f, 0xc8, 0xb3, 0xf3, 0x64, 0x81, 0x34, 0xbb, 0x7d, 0x44, 0x15, 0x8f, 0xf8, 0x4d};
    Bytes resp(crypto::RESPONSE_SIZE);
    crypto::compute_response(key.data(), challenge.data(), resp.data());
    EXPECT_EQ(resp, want);
    EXPECT_TRUE(crypto::verify_response(key.data(), challenge.data(), resp.data()));
    resp[31] ^= 1;
    EXPECT_FALSE(crypto::verify_response(key.data(), challenge.data(), resp.data()));
}

// ---- Argon2id auth key ------------------------------------------------------------------

TEST(AuthKey, MatchesIndependentArgon2id) {
    const Bytes want = {
        0xc0, 0x5c, 0xe4, 0xc4, 0xdd, 0x7e, 0x0e, 0x45, 0xee, 0x60, 0x11, 0xcc, 0x59, 0xd0, 0x68, 0xad,
        0xe4, 0x7d, 0xf1, 0xb0, 0x1f, 0xc0, 0xcf, 0x9c, 0xd4, 0x67, 0x8b, 0xdf, 0x68, 0xa5, 0xb7, 0xb0};
    Bytes key(crypto::KEY_SIZE);
    ASSERT_TRUE(crypto::derive_auth_key("correct horse battery staple", testKdf(), key.data()));
    EXPECT_EQ(key, want);
}

TEST(AuthKey, RefusesCostOutsideLimits) {
    uint8_t key[crypto::KEY_SIZE];
    crypto::KdfParams kdf = testKdf();
    EXPECT_TRUE(crypto::kdf_params_ok(kdf));

    crypto::KdfParams cheap = kdf;
    cheap.opslimit = crypto::KDF_OPSLIMIT_MIN - 1;
    EXPECT_FALSE(crypto::derive_auth_key("pw", cheap, key));
    cheap = kdf;
    cheap.memlimit = crypto::KDF_MEMLIMIT_MIN - 1;
    EXPECT_FALSE(crypto::derive_auth_key("pw", cheap, key));

    crypto::KdfParams huge = kdf;
    huge.opslimit = crypto::KDF_OPSLIMIT_MAX + 1;
    EXPECT_FALSE(crypto::derive_auth_key("pw", huge, key));
    huge = kdf;
    huge.memlimit = crypto::KDF_MEMLIMIT_MAX + 1;
    EXPECT_FALSE(crypto::derive_auth_key("pw", huge, key));
}

TEST(AuthKeyFile, NewFileIsSaltedAndValid) {
    crypto::AuthKeyFile a, b;
    ASSERT_TRUE(crypto::make_auth_key_file("hunter2", a));
    ASSERT_TRUE(crypto::make_auth_key_file("hunter2", b));
    EXPECT_TRUE(crypto::auth_key_file_ok(a));
    EXPECT_EQ(a.kdf.opslimit, crypto::KDF_OPSLIMIT);
    EXPECT_EQ(a.kdf.memlimit, crypto::KDF_MEMLIMIT);
    // Same password, different salt: different keys.
    EXPECT_NE(memcmp(a.kdf.salt, b.kdf.salt, crypto::SALT_SIZE), 0);
    EXPECT_NE(memcmp(a.key, b.key, crypto::KEY_SIZE), 0);
}

TEST(AuthKeyFile, RefusesBadMagicAndCost) {
    crypto::AuthKeyFile f;
    ASSERT_TRUE(crypto::make_auth_key_file("hunter2", f));

    crypto::AuthKeyFile bad = f;
    bad.magic[6] = '2';
    EXPECT_FALSE(crypto::auth_key_file_ok(bad));
    bad = f;
    bad.kdf.memlimit = crypto::KDF_MEMLIMIT_MIN / 2;
    EXPECT_FALSE(crypto::auth_key_file_ok(bad));
}

// Both sides of the handshake in one process: Linux holds auth.key, Windows only the password.
TEST(Handshake, WindowsPasswordMatchesLinuxKeyFile) {
    crypto::AuthKeyFile file;
    ASSERT_TRUE(crypto::make_auth_key_file("hunter2", file));

    HandshakeChallenge chall;
    crypto::gen_challenge(chall.challenge);
    chall.kdf = file.kdf;

    // Windows
    uint8_t winKey[crypto::KEY_SIZE];
    ASSERT_TRUE(crypto::derive_auth_key("hunter2", chall.kdf, winKey));
    HandshakeResponse resp = {};
    crypto::compute_response(winKey, chall.challenge, resp.response);
    Bytes login = seq(9, sizeof(resp.login_enc) - crypto::OVERHEAD);
    resp.login_enc_len = (uint16_t)crypto::encrypt_packet(winKey, 1234, 99, login.data(),
                                                          login.size(), resp.login_enc);

    // Linux
    EXPECT_TRUE(crypto::verify_response(file.key, chall.challenge, resp.response));
    Bytes out(login.size());
    EXPECT_EQ(crypto::decrypt_packet(file.key, resp.login_enc, resp.login_enc_len, out.data()),
              login.size());
    EXPECT_EQ(out, login);

    // Wrong password on Windows
    uint8_t wrongKey[crypto::KEY_SIZE];
    ASSERT_TRUE(crypto::derive_auth_key("hunter3", chall.kdf, wrongKey));
    crypto::compute_response(wrongKey, chall.challenge, resp.response);
    EXPECT_FALSE(crypto::verify_response(file.key, chall.challenge, resp.response));
}

}  // namespace
