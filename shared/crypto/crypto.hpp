#pragma once
// KalleSync crypto — single header, no dynamic allocation on hot path.
// Works on Linux (getrandom) and Windows (BCryptGenRandom).
//
// Auth flow (handshake):
//   Linux stores SHA256(password) in auth.key — never the password itself.
//   1. Linux sends 32-byte random challenge
//   2. Windows: user types password → derive_auth_key() → compute_response()
//   3. Linux: verify_response() with stored auth key
//   4. If valid: gen_session_keys() → send SessionKeys + ConfigToWin
//
// Session key usage:
//   captureKey: Linux encrypts frames, Windows decrypts
//   telemKey:   both sides encrypt their own telemetry send with this key
//   Counter:    per-stream uint64, increments each packet, never reused
//
// Packet layout: [nonce:12][ciphertext:N][tag:16]  (+28 bytes overhead)

#include <cstdint>
#include <cstring>
#include <cstddef>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <bcrypt.h>
#  pragma comment(lib, "bcrypt.lib")
#else
#  include <sys/random.h>
#endif

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#  include <immintrin.h>
#  define KALLE_HAVE_SSE2 1
#  if defined(__AVX2__)
#    define KALLE_HAVE_AVX2 1
#  endif
#endif

namespace crypto {

// ============================================================================
// Constants
// ============================================================================

constexpr size_t KEY_SIZE       = 32;
constexpr size_t NONCE_SIZE     = 12;
constexpr size_t TAG_SIZE       = 16;
constexpr size_t OVERHEAD       = NONCE_SIZE + TAG_SIZE;  // 28 bytes per packet
constexpr size_t CHALLENGE_SIZE = 32;
constexpr size_t RESPONSE_SIZE  = 32;

// Sent by Linux inside handshake response — packed for wire
#pragma pack(push, 1)
struct SessionKeys {
    uint8_t captureKey[KEY_SIZE];  // Linux encrypts frames with this
    uint8_t telemKey[KEY_SIZE];    // both sides encrypt telemetry sends with this
    uint8_t AudioKey[KEY_SIZE];
};
#pragma pack(pop)

// ============================================================================
// Primitives (internal)
// ============================================================================

namespace detail {

inline uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

inline void quarter_round(uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    a += b; d ^= a; d = rotl32(d, 16);
    c += d; b ^= c; b = rotl32(b, 12);
    a += b; d ^= a; d = rotl32(d,  8);
    c += d; b ^= c; b = rotl32(b,  7);
}

inline uint32_t load32_le(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline void store32_le(uint8_t* p, uint32_t v) {
    p[0]=uint8_t(v); p[1]=uint8_t(v>>8); p[2]=uint8_t(v>>16); p[3]=uint8_t(v>>24);
}
inline void store64_le(uint8_t* p, uint64_t v) {
    store32_le(p,     uint32_t(v));
    store32_le(p + 4, uint32_t(v >> 32));
}

// ============================================================================
// ChaCha20
// ============================================================================

class ChaCha20 {
public:
    void set_key(const uint8_t* key) {
        state_[0]=0x61707865; state_[1]=0x3320646e;
        state_[2]=0x79622d32; state_[3]=0x6b206574;
        for (int i = 0; i < 8; i++) state_[4+i] = load32_le(key + i*4);
    }
    void set_nonce(const uint8_t* nonce, uint32_t counter = 0) {
        state_[12] = counter;
        state_[13] = load32_le(nonce);
        state_[14] = load32_le(nonce + 4);
        state_[15] = load32_le(nonce + 8);
    }
    void block(uint8_t* out) {
        uint32_t x[16];
        memcpy(x, state_, 64);
        for (int i = 0; i < 10; i++) {
            quarter_round(x[0],x[4],x[8], x[12]); quarter_round(x[1],x[5],x[9], x[13]);
            quarter_round(x[2],x[6],x[10],x[14]); quarter_round(x[3],x[7],x[11],x[15]);
            quarter_round(x[0],x[5],x[10],x[15]); quarter_round(x[1],x[6],x[11],x[12]);
            quarter_round(x[2],x[7],x[8], x[13]); quarter_round(x[3],x[4],x[9], x[14]);
        }
        for (int i = 0; i < 16; i++) store32_le(out + i*4, x[i] + state_[i]);
        state_[12]++;
    }
    void encrypt(const uint8_t* in, uint8_t* out, size_t len) {
        uint8_t buf[64];
        while (len >= 64) {
            block(buf);
            for (int i = 0; i < 64; i++) out[i] = in[i] ^ buf[i];
            in += 64; out += 64; len -= 64;
        }
        if (len > 0) {
            block(buf);
            for (size_t i = 0; i < len; i++) out[i] = in[i] ^ buf[i];
        }
    }
private:
    uint32_t state_[16];
};

// ============================================================================
// Poly1305
// ============================================================================

class Poly1305 {
public:
    void init(const uint8_t* key) {
        r_[0] = load32_le(key)      & 0x0fffffff;
        r_[1] = load32_le(key + 4)  & 0x0ffffffc;
        r_[2] = load32_le(key + 8)  & 0x0ffffffc;
        r_[3] = load32_le(key + 12) & 0x0ffffffc;
        s_[0] = load32_le(key + 16); s_[1] = load32_le(key + 20);
        s_[2] = load32_le(key + 24); s_[3] = load32_le(key + 28);
        h_[0]=h_[1]=h_[2]=h_[3]=h_[4]=0;
        leftover_ = 0;
    }
    void update(const uint8_t* data, size_t len) {
        if (leftover_) {
            size_t want = 16 - leftover_;
            if (want > len) want = len;
            memcpy(buf_ + leftover_, data, want);
            leftover_ += want; data += want; len -= want;
            if (leftover_ < 16) return;
            process_block(buf_, 16); leftover_ = 0;
        }
        while (len >= 16) { process_block(data, 16); data += 16; len -= 16; }
        if (len > 0) { memcpy(buf_, data, len); leftover_ = len; }
    }
    void finish(uint8_t* tag) {
        if (leftover_ > 0) {
            buf_[leftover_] = 1;
            memset(buf_ + leftover_ + 1, 0, 16 - leftover_ - 1);
            process_block(buf_, leftover_);
        }
        uint32_t h0=h_[0],h1=h_[1],h2=h_[2],h3=h_[3],h4=h_[4];
        uint32_t c=(h4>>2)+(h4&~3u); h4&=3; h0+=c;
        c=h0>>26; h0&=0x3ffffff; h1+=c;
        c=h1>>26; h1&=0x3ffffff; h2+=c;
        c=h2>>26; h2&=0x3ffffff; h3+=c;
        c=h3>>26; h3&=0x3ffffff; h4+=c;
        c=(h4>>2)+(h4&~3u); h4&=3; h0+=c;
        uint32_t g0=h0+5; c=g0>>26; g0&=0x3ffffff;
        uint32_t g1=h1+c; c=g1>>26; g1&=0x3ffffff;
        uint32_t g2=h2+c; c=g2>>26; g2&=0x3ffffff;
        uint32_t g3=h3+c; c=g3>>26; g3&=0x3ffffff;
        uint32_t g4=h4+c-4;
        uint32_t mask=(g4>>31)-1;
        g0&=mask; g1&=mask; g2&=mask; g3&=mask; g4&=mask; mask=~mask;
        h0=(h0&mask)|g0; h1=(h1&mask)|g1; h2=(h2&mask)|g2;
        h3=(h3&mask)|g3; h4=(h4&mask)|g4;
        uint64_t f0=((uint64_t)h0|(uint64_t)(h1<<26))+(uint64_t)s_[0];
        uint64_t f1=((uint64_t)(h1>>6)|(uint64_t)(h2<<20))+(uint64_t)s_[1];
        uint64_t f2=((uint64_t)(h2>>12)|(uint64_t)(h3<<14))+(uint64_t)s_[2];
        uint64_t f3=((uint64_t)(h3>>18)|(uint64_t)(h4<<8))+(uint64_t)s_[3];
        f1+=f0>>32; f2+=f1>>32; f3+=f2>>32;
        store32_le(tag,    uint32_t(f0)); store32_le(tag+4,  uint32_t(f1));
        store32_le(tag+8,  uint32_t(f2)); store32_le(tag+12, uint32_t(f3));
    }
private:
    void process_block(const uint8_t* data, size_t len) {
        uint32_t hibit = (len < 16) ? 0u : (1u << 24);
        uint32_t t0=load32_le(data),    t1=load32_le(data+4),
                 t2=load32_le(data+8),  t3=load32_le(data+12);
        h_[0] += t0 & 0x3ffffff;
        h_[1] += ((t0>>26)|(t1<<6))  & 0x3ffffff;
        h_[2] += ((t1>>20)|(t2<<12)) & 0x3ffffff;
        h_[3] += ((t2>>14)|(t3<<18)) & 0x3ffffff;
        h_[4] += (t3>>8) | hibit;
        uint64_t d0=(uint64_t)h_[0]*r_[0]+(uint64_t)h_[1]*(r_[3]*5)+(uint64_t)h_[2]*(r_[2]*5)+(uint64_t)h_[3]*(r_[1]*5)+(uint64_t)h_[4]*(r_[0]*5);
        uint64_t d1=(uint64_t)h_[0]*r_[1]+(uint64_t)h_[1]*r_[0]    +(uint64_t)h_[2]*(r_[3]*5)+(uint64_t)h_[3]*(r_[2]*5)+(uint64_t)h_[4]*(r_[1]*5);
        uint64_t d2=(uint64_t)h_[0]*r_[2]+(uint64_t)h_[1]*r_[1]    +(uint64_t)h_[2]*r_[0]    +(uint64_t)h_[3]*(r_[3]*5)+(uint64_t)h_[4]*(r_[2]*5);
        uint64_t d3=(uint64_t)h_[0]*r_[3]+(uint64_t)h_[1]*r_[2]    +(uint64_t)h_[2]*r_[1]    +(uint64_t)h_[3]*r_[0]    +(uint64_t)h_[4]*(r_[3]*5);
        uint64_t d4=(uint64_t)h_[4]*(r_[0]&3);
        uint64_t cc;
        cc=d0>>26; h_[0]=uint32_t(d0)&0x3ffffff; d1+=cc;
        cc=d1>>26; h_[1]=uint32_t(d1)&0x3ffffff; d2+=cc;
        cc=d2>>26; h_[2]=uint32_t(d2)&0x3ffffff; d3+=cc;
        cc=d3>>26; h_[3]=uint32_t(d3)&0x3ffffff; d4+=cc;
        cc=d4>>26; h_[4]=uint32_t(d4)&0x3ffffff; h_[0]+=uint32_t(cc)*5;
        cc=h_[0]>>26; h_[0]&=0x3ffffff; h_[1]+=uint32_t(cc);
    }
    uint32_t r_[4], s_[4], h_[5];
    uint8_t  buf_[16];
    size_t   leftover_;
};

// ============================================================================
// SHA-256  (used for auth key derivation and HMAC)
// ============================================================================

class SHA256 {
public:
    SHA256() { reset(); }
    void reset() {
        h_[0]=0x6a09e667; h_[1]=0xbb67ae85; h_[2]=0x3c6ef372; h_[3]=0xa54ff53a;
        h_[4]=0x510e527f; h_[5]=0x9b05688c; h_[6]=0x1f83d9ab; h_[7]=0x5be0cd19;
        total_=0; buf_len_=0;
    }
    void update(const uint8_t* data, size_t len) {
        total_ += len;
        if (buf_len_ > 0) {
            size_t fill = 64 - buf_len_;
            if (len < fill) { memcpy(buf_+buf_len_, data, len); buf_len_+=len; return; }
            memcpy(buf_+buf_len_, data, fill);
            transform(buf_); data+=fill; len-=fill; buf_len_=0;
        }
        while (len >= 64) { transform(data); data+=64; len-=64; }
        if (len > 0) { memcpy(buf_, data, len); buf_len_=len; }
    }
    void finish(uint8_t* out) {
        uint64_t bits = total_*8;
        uint8_t pad=0x80; update(&pad,1); pad=0;
        while (buf_len_ != 56) update(&pad,1);
        uint8_t be[8];
        for (int i=7;i>=0;i--) { be[i]=uint8_t(bits); bits>>=8; }
        update(be,8);
        for (int i=0;i<8;i++) {
            out[i*4+0]=uint8_t(h_[i]>>24); out[i*4+1]=uint8_t(h_[i]>>16);
            out[i*4+2]=uint8_t(h_[i]>>8);  out[i*4+3]=uint8_t(h_[i]);
        }
    }
private:
    static uint32_t rotr(uint32_t x,int n){ return (x>>n)|(x<<(32-n)); }
    static uint32_t ch (uint32_t x,uint32_t y,uint32_t z){ return (x&y)^(~x&z); }
    static uint32_t maj(uint32_t x,uint32_t y,uint32_t z){ return (x&y)^(x&z)^(y&z); }
    static uint32_t sig0(uint32_t x){ return rotr(x,2)^rotr(x,13)^rotr(x,22); }
    static uint32_t sig1(uint32_t x){ return rotr(x,6)^rotr(x,11)^rotr(x,25); }
    static uint32_t gam0(uint32_t x){ return rotr(x,7)^rotr(x,18)^(x>>3); }
    static uint32_t gam1(uint32_t x){ return rotr(x,17)^rotr(x,19)^(x>>10); }
    void transform(const uint8_t* b) {
        static const uint32_t K[64]={
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
        };
        uint32_t w[64];
        for (int i=0;i<16;i++) w[i]=(uint32_t(b[i*4])<<24)|(uint32_t(b[i*4+1])<<16)|(uint32_t(b[i*4+2])<<8)|b[i*4+3];
        for (int i=16;i<64;i++) w[i]=gam1(w[i-2])+w[i-7]+gam0(w[i-15])+w[i-16];
        uint32_t a=h_[0],bv=h_[1],c=h_[2],d=h_[3],e=h_[4],f=h_[5],g=h_[6],hv=h_[7];
        for (int i=0;i<64;i++){
            uint32_t t1=hv+sig1(e)+ch(e,f,g)+K[i]+w[i];
            uint32_t t2=sig0(a)+maj(a,bv,c);
            hv=g;g=f;f=e;e=d+t1;d=c;c=bv;bv=a;a=t1+t2;
        }
        h_[0]+=a;h_[1]+=bv;h_[2]+=c;h_[3]+=d;h_[4]+=e;h_[5]+=f;h_[6]+=g;h_[7]+=hv;
    }
    uint32_t h_[8];
    uint8_t  buf_[64];
    size_t   buf_len_;
    uint64_t total_;
};

inline void hmac_sha256(const uint8_t* key, size_t key_len,
                         const uint8_t* data, size_t data_len,
                         uint8_t out[32]) {
    uint8_t k_pad[64]={};
    if (key_len > 64) { SHA256 h; h.update(key,key_len); h.finish(k_pad); }
    else               memcpy(k_pad, key, key_len);
    uint8_t i_pad[64], o_pad[64];
    for (int i=0;i<64;i++) { i_pad[i]=k_pad[i]^0x36; o_pad[i]=k_pad[i]^0x5c; }
    uint8_t inner[32];
    SHA256 h1; h1.update(i_pad,64); h1.update(data,data_len); h1.finish(inner);
    SHA256 h2; h2.update(o_pad,64); h2.update(inner,32);      h2.finish(out);
}

} // namespace detail

// ============================================================================
// OS CSPRNG
// ============================================================================

inline void gen_random(uint8_t* buf, size_t len) {
#ifdef _WIN32
    BCryptGenRandom(nullptr, (PUCHAR)buf, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
#else
    getrandom(buf, len, 0);
#endif
}

// ============================================================================
// Authentication
// ============================================================================

// Derive a 32-byte auth key from a plaintext password.
// Linux: run once at setup, save result to auth.key file.
// Windows: call at startup with user-entered password, use in-memory only.
// auth_key = SHA256(password) — Linux never sees the password, only this.
inline void derive_auth_key(const char* password, uint8_t auth_key[KEY_SIZE]) {
    detail::SHA256 h;
    h.update(reinterpret_cast<const uint8_t*>(password), strlen(password));
    h.finish(auth_key);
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
    detail::hmac_sha256(auth_key, KEY_SIZE, challenge, CHALLENGE_SIZE, response);
}

// Linux calls: verify Windows's response against locally stored auth_key.
// Constant-time comparison — safe against timing attacks.
// Returns true if authenticated.
inline bool verify_response(const uint8_t stored_auth_key[KEY_SIZE],
                             const uint8_t challenge[CHALLENGE_SIZE],
                             const uint8_t response[RESPONSE_SIZE]) {
    uint8_t expected[RESPONSE_SIZE];
    detail::hmac_sha256(stored_auth_key, KEY_SIZE, challenge, CHALLENGE_SIZE, expected);
    uint8_t diff = 0;
    for (int i = 0; i < (int)RESPONSE_SIZE; i++) diff |= expected[i] ^ response[i];
    return diff == 0;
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
    uint8_t nonce[NONCE_SIZE] = {};
    detail::store64_le(nonce,     counter);
    detail::store32_le(nonce + 8, stream_id);

    uint8_t* out_nonce      = out;
    uint8_t* out_ciphertext = out + NONCE_SIZE;
    uint8_t* out_tag        = out + NONCE_SIZE + in_len;

    memcpy(out_nonce, nonce, NONCE_SIZE);

    detail::ChaCha20 chacha;
    chacha.set_key(key);
    chacha.set_nonce(nonce, 0);

    uint8_t poly_key[64];
    chacha.block(poly_key);  // block 0 → Poly1305 key (first 32 bytes)

    chacha.set_nonce(nonce, 1);
    chacha.encrypt(in, out_ciphertext, in_len);

    detail::Poly1305 poly;
    poly.init(poly_key);
    poly.update(out_ciphertext, in_len);
    if (in_len % 16 != 0) {
        uint8_t pad[16] = {};
        poly.update(pad, 16 - (in_len % 16));
    }
    uint8_t lengths[16] = {};
    detail::store64_le(lengths,     0);              // aad_len = 0
    detail::store64_le(lengths + 8, (uint64_t)in_len);
    poly.update(lengths, 16);
    poly.finish(out_tag);

    return in_len + OVERHEAD;
}

// Returns decrypted length, or 0 if authentication tag fails.
inline size_t decrypt_packet(const uint8_t* key,
                              const uint8_t* packet, size_t packet_len,
                              uint8_t* out) {
    if (packet_len < OVERHEAD) return 0;

    const uint8_t* nonce      = packet;
    const uint8_t* ciphertext = packet + NONCE_SIZE;
    size_t         ct_len     = packet_len - OVERHEAD;
    const uint8_t* tag        = packet + packet_len - TAG_SIZE;

    detail::ChaCha20 chacha;
    chacha.set_key(key);
    chacha.set_nonce(nonce, 0);

    uint8_t poly_key[64];
    chacha.block(poly_key);

    // Verify tag BEFORE decrypting
    detail::Poly1305 poly;
    poly.init(poly_key);
    poly.update(ciphertext, ct_len);
    if (ct_len % 16 != 0) {
        uint8_t pad[16] = {};
        poly.update(pad, 16 - (ct_len % 16));
    }
    uint8_t lengths[16] = {};
    detail::store64_le(lengths,     0);
    detail::store64_le(lengths + 8, (uint64_t)ct_len);
    poly.update(lengths, 16);

    uint8_t computed_tag[TAG_SIZE];
    poly.finish(computed_tag);

    uint8_t diff = 0;
    for (int i = 0; i < (int)TAG_SIZE; i++) diff |= computed_tag[i] ^ tag[i];
    if (diff != 0) return 0;  // authentication failed

    chacha.set_nonce(nonce, 1);
    chacha.encrypt(ciphertext, out, ct_len);
    return ct_len;
}

} // namespace crypto
