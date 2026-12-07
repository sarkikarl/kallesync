#pragma once
// KalleSync crypto: thin wrappers over libsodium, used by both sides. Nothing on the
// per-packet path allocates.
//
// Call crypto::init() once at startup, before anything else here. It lets libsodium pick
// the fastest code for the CPU (SSSE3/AVX2 ChaCha20, SSE2 Poly1305). Without it everything
// still works, on libsodium's slower portable code.
//
// Auth key:
//   kallesync-setup-auth picks a random salt and stores key = Argon2id(password, salt) in
//   auth.key, with the salt and the Argon2id cost. Never the password itself.
//
// Handshake (wire structs in handshake.hpp):
//   1. Linux sends a 32-byte random challenge, plus the salt and cost from auth.key
//   2. Windows: user's password → derive_auth_key() → compute_response()
//   3. Linux: verify_response() with the key from auth.key
//   4. If valid: gen_session_keys() → send SessionKeys in HandshakeConfig
//
// Session key usage:
//   captureKey: Linux encrypts frames, Windows decrypts
//   telemKey:   both sides encrypt their own telemetry send with this key
//   AudioKey:   Linux encrypts audio, Windows decrypts
//   Counter:    per-stream uint64, increments each packet, never reused
//
// Packets are ChaCha20-Poly1305 (IETF, RFC 8439) with no additional data:
//   [nonce:12][ciphertext:N][tag:16]  (+28 bytes overhead)

#include <sodium.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
// Not needed here: several viewer files get Winsock and windows.h through this header, in
// the order Winsock needs (winsock2.h before windows.h). Remove once they include them.
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#endif

namespace crypto {

// ============================================================================
// Constants
// ============================================================================

constexpr size_t KEY_SIZE       = crypto_aead_chacha20poly1305_ietf_KEYBYTES;   // 32
constexpr size_t NONCE_SIZE     = crypto_aead_chacha20poly1305_ietf_NPUBBYTES;  // 12
constexpr size_t TAG_SIZE       = crypto_aead_chacha20poly1305_ietf_ABYTES;     // 16
constexpr size_t OVERHEAD       = NONCE_SIZE + TAG_SIZE;  // 28 bytes per packet
constexpr size_t CHALLENGE_SIZE = 32;
constexpr size_t RESPONSE_SIZE  = crypto_auth_hmacsha256_BYTES;                  // 32
constexpr size_t SALT_SIZE      = crypto_pwhash_argon2id_SALTBYTES;              // 16

static_assert(KEY_SIZE == 32 && NONCE_SIZE == 12 && TAG_SIZE == 16 && SALT_SIZE == 16,
              "wire sizes changed");
static_assert(KEY_SIZE == crypto_auth_hmacsha256_KEYBYTES, "the auth key is also the HMAC key");

// Argon2id cost of new auth keys: libsodium's "interactive" level, 2 passes over 64 MiB.
// The viewer pays it once per connection, about 0.1 s. auth.key records the cost, so a
// key made with another cost keeps working as long as it is within the limits below.
constexpr uint32_t KDF_OPSLIMIT = crypto_pwhash_argon2id_OPSLIMIT_INTERACTIVE;
constexpr uint32_t KDF_MEMLIMIT = crypto_pwhash_argon2id_MEMLIMIT_INTERACTIVE;

// The viewer refuses a cost outside these limits. Below them, a fake server could ask for
// a cheap key and guess the password offline from the reply; above them, it could make
// the viewer run out of memory.
constexpr uint32_t KDF_OPSLIMIT_MIN = crypto_pwhash_argon2id_OPSLIMIT_INTERACTIVE;  // 2
constexpr uint32_t KDF_MEMLIMIT_MIN = crypto_pwhash_argon2id_MEMLIMIT_INTERACTIVE;  // 64 MiB
constexpr uint32_t KDF_OPSLIMIT_MAX = crypto_pwhash_argon2id_OPSLIMIT_SENSITIVE;    // 4
constexpr uint32_t KDF_MEMLIMIT_MAX = crypto_pwhash_argon2id_MEMLIMIT_SENSITIVE;    // 1 GiB

#pragma pack(push, 1)

// Sent by Linux inside the handshake config
struct SessionKeys {
    uint8_t captureKey[KEY_SIZE];  // Linux encrypts frames with this
    uint8_t telemKey[KEY_SIZE];    // both sides encrypt telemetry sends with this
    uint8_t AudioKey[KEY_SIZE];    // Linux encrypts audio with this
};

// Argon2id salt and cost. Stored in auth.key and sent to Windows in the challenge.
struct KdfParams {
    uint8_t  salt[SALT_SIZE];
    uint32_t opslimit;   // passes over memory
    uint32_t memlimit;   // bytes
};

// auth.key on Linux, written by kallesync-setup-auth. Keys from before Argon2id are
// 32 bytes (SHA256 of the password) and are refused.
struct AuthKeyFile {
    char      magic[8];        // AUTH_FILE_MAGIC
    KdfParams kdf;
    uint8_t   key[KEY_SIZE];   // Argon2id(password, kdf)
};

#pragma pack(pop)

static_assert(sizeof(SessionKeys) == 96, "SessionKeys wire size changed");
static_assert(sizeof(KdfParams)   == 24, "KdfParams wire size changed");
static_assert(sizeof(AuthKeyFile) == 64, "auth.key size changed");

// inline: one array for the whole program, as the inline functions below pass its address.
inline constexpr char AUTH_FILE_MAGIC[8] = "KSAUTH1";   // + NUL: 8 bytes

namespace detail {

inline void store32_le(uint8_t* p, uint32_t v) {
    p[0]=uint8_t(v); p[1]=uint8_t(v>>8); p[2]=uint8_t(v>>16); p[3]=uint8_t(v>>24);
}
inline void store64_le(uint8_t* p, uint64_t v) {
    store32_le(p,     uint32_t(v));
    store32_le(p + 4, uint32_t(v >> 32));
}

} // namespace detail

// ============================================================================
// Setup
// ============================================================================

// Call once at startup. False if libsodium can't start: then nothing here is safe to use.
inline bool init() {
    return sodium_init() >= 0;
}

// OS CSPRNG. Aborts the program if the OS can't supply random bytes.
inline void gen_random(uint8_t* buf, size_t len) {
    randombytes_buf(buf, len);
}

// ============================================================================
// Authentication
// ============================================================================

// True if the Argon2id cost is one the viewer accepts.
inline bool kdf_params_ok(const KdfParams& kdf) {
    return kdf.opslimit >= KDF_OPSLIMIT_MIN && kdf.opslimit <= KDF_OPSLIMIT_MAX &&
           kdf.memlimit >= KDF_MEMLIMIT_MIN && kdf.memlimit <= KDF_MEMLIMIT_MAX;
}

// Derives the 32-byte auth key from a password with Argon2id.
// Windows: per connection, with the salt and cost from Linux's challenge.
// Linux: once, in kallesync-setup-auth.
// Returns false if the cost is outside the accepted limits or Argon2id fails (out of memory).
inline bool derive_auth_key(const char* password, const KdfParams& kdf,
                            uint8_t auth_key[KEY_SIZE]) {
    if (!kdf_params_ok(kdf)) return false;
    return crypto_pwhash(auth_key, KEY_SIZE, password, strlen(password), kdf.salt,
                         kdf.opslimit, kdf.memlimit, crypto_pwhash_ALG_ARGON2ID13) == 0;
}

// kallesync-setup-auth: fills out with a fresh salt, the default cost and the key for
// password. Returns false if Argon2id fails.
inline bool make_auth_key_file(const char* password, AuthKeyFile& out) {
    memcpy(out.magic, AUTH_FILE_MAGIC, sizeof(out.magic));
    gen_random(out.kdf.salt, SALT_SIZE);
    out.kdf.opslimit = KDF_OPSLIMIT;
    out.kdf.memlimit = KDF_MEMLIMIT;
    return derive_auth_key(password, out.kdf, out.key);
}

// Linux: true if an auth.key read from disk has the right format and a cost the viewer accepts.
inline bool auth_key_file_ok(const AuthKeyFile& f) {
    return memcmp(f.magic, AUTH_FILE_MAGIC, sizeof(f.magic)) == 0 && kdf_params_ok(f.kdf);
}

// Linux calls: generate a fresh 32-byte challenge to send to Windows.
// Prevents replay attacks — challenge is different every connection.
inline void gen_challenge(uint8_t challenge[CHALLENGE_SIZE]) {
    gen_random(challenge, CHALLENGE_SIZE);
}

// Windows calls: compute HMAC response to Linux's challenge.
// response = HMAC-SHA256(auth_key, challenge)
inline void compute_response(const uint8_t auth_key[KEY_SIZE],
                             const uint8_t challenge[CHALLENGE_SIZE],
                             uint8_t response[RESPONSE_SIZE]) {
    crypto_auth_hmacsha256(response, challenge, CHALLENGE_SIZE, auth_key);
}

// Linux calls: verify Windows's response against the stored auth key.
// Constant-time comparison. Returns true if authenticated.
inline bool verify_response(const uint8_t stored_auth_key[KEY_SIZE],
                            const uint8_t challenge[CHALLENGE_SIZE],
                            const uint8_t response[RESPONSE_SIZE]) {
    return crypto_auth_hmacsha256_verify(response, challenge, CHALLENGE_SIZE,
                                         stored_auth_key) == 0;
}

// ============================================================================
// Session key generation (Linux calls after successful auth)
// ============================================================================

inline SessionKeys gen_session_keys() {
    SessionKeys sk;
    gen_random(sk.captureKey, KEY_SIZE);
    gen_random(sk.telemKey,   KEY_SIZE);
    gen_random(sk.AudioKey,   KEY_SIZE);
    return sk;
}

// ============================================================================
// Packet encrypt / decrypt  — zero dynamic allocation
//
// Nonce layout: [counter:8 LE][stream_id:4 LE]
//   counter: per-connection uint64 incremented each packet (caller tracks)
//   stream_id: distinguishes capture (0) from telemetry (1) if same key reused
//
// out buffer for encrypt must be at least (in_len + OVERHEAD) bytes.
// out buffer for decrypt must be at least (packet_len - OVERHEAD) bytes.
// ============================================================================

inline size_t encrypt_packet(const uint8_t* key,
                             uint64_t counter, uint32_t stream_id,
                             const uint8_t* in, size_t in_len,
                             uint8_t* out) {
    uint8_t* nonce = out;
    detail::store64_le(nonce,     counter);
    detail::store32_le(nonce + 8, stream_id);

    crypto_aead_chacha20poly1305_ietf_encrypt_detached(
        out + NONCE_SIZE,            // ciphertext
        out + NONCE_SIZE + in_len,   // tag
        nullptr,
        in, in_len,
        nullptr, 0,                  // no additional data
        nullptr, nonce, key);
    return in_len + OVERHEAD;
}

// Returns decrypted length, or 0 if the packet is too short or its tag doesn't verify.
// The tag is checked before anything is decrypted.
inline size_t decrypt_packet(const uint8_t* key,
                             const uint8_t* packet, size_t packet_len,
                             uint8_t* out) {
    if (packet_len < OVERHEAD) return 0;

    const uint8_t* nonce      = packet;
    const uint8_t* ciphertext = packet + NONCE_SIZE;
    size_t         ct_len     = packet_len - OVERHEAD;
    const uint8_t* tag        = packet + packet_len - TAG_SIZE;

    if (crypto_aead_chacha20poly1305_ietf_decrypt_detached(
            out, nullptr, ciphertext, ct_len, tag, nullptr, 0, nonce, key) != 0)
        return 0;  // authentication failed
    return ct_len;
}

} // namespace crypto
