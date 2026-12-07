# 007 — auth.key is unsalted SHA-256 of the password

**Area:** security · **Priority:** medium

## Problem
`crypto::derive_auth_key()` stores `SHA256(password)` in `auth.key` (see `shared/crypto/crypto.hpp`). That is fast to brute-force, and the lack of a salt means identical passwords give identical keys. Anyone who can read `auth.key`, or who records a handshake (challenge + HMAC response), can guess passwords offline.

The other handshake notes that were here (unauthenticated hello, no timeouts, no rate limit, unauthenticated frame metadata) moved to [015](../015-handshake-hardening.md).

## Proposed fix
- Use a slow, salted KDF (Argon2id or PBKDF2-HMAC-SHA256 with a high iteration count). Store `salt || key` in `auth.key` and send the salt in the challenge.
- ~~Make `auth.key` readable by root only (`chmod 600`) in `install.sh`.~~ Done: it lives in `/etc/kallesync/auth.key` with mode `0600`, and `kallesync` refuses a key other users can read (see TODO 001).

## Done
- All crypto goes through libsodium. `shared/crypto/crypto.hpp` keeps its API, but the hand-written ChaCha20, Poly1305 and SHA-256 are gone. Linux uses the `libsodium-dev` package. Windows uses vcpkg's `libsodium`, linked statically. `crypto::init()` runs once at startup in `kallesync`, `setup_auth` and the viewer's `InitConfig()`.
- **Auth key:** `kallesync-setup-auth` picks a random 16-byte salt and derives the key with Argon2id (`crypto_pwhash`) at libsodium's "interactive" cost: 2 passes over 64 MiB. `auth.key` is now 64 bytes (`crypto::AuthKeyFile`): the magic `KSAUTH1`, then the salt, the cost and the key.
- **Handshake:** the challenge carries the salt and the cost, so `HandshakeChallenge` grew from 32 to 56 bytes. The viewer keeps the password until the challenge arrives, then derives the key and wipes it when the handshake ends. It refuses a cost below 2 passes / 64 MiB, because a fake server could otherwise ask for a cheap key and guess the password offline from the reply. It also refuses a cost above 4 passes / 1 GiB, to protect its memory. `auth.key` records the cost, so it can be raised later without changing the protocol.
- **Old keys:** `kallesync` refuses a 32-byte SHA-256 key at startup and says to run `sudo kallesync-setup-auth`. `install.sh` removes such keys and asks for the password again; it can stay the same. Old and new versions can't log in to each other, so update the viewer and the backend together.
- **Poly1305 bug, fixed by this change:** the old hand-written Poly1305 mixed 26-bit limbs with 32-bit words. Its tags didn't match RFC 8439: for the §2.5.2 test vector it gave `8ca40749…` instead of `a8061dc1…`. So every packet's MAC was a non-standard function whose security nobody had analysed. The ChaCha20 part was correct. libsodium's tags are standard, which is another reason old and new versions can't talk to each other.
- **Speed:** old against new `encrypt_packet` / `decrypt_packet`, built with -O3 (the CMake Release build), best of 7 runs on one core of a Xeon E5-2699 v4 (2.2 GHz, AVX2):

  | Packet | Old | libsodium |
  |---|---|---|
  | Video frame, 64 KiB – 1 MiB | ~300 MB/s | ~980 MB/s (3.2–3.5× faster) |
  | Audio, 960 B | 3.35 µs | 1.66 µs (2× faster) |
  | Telemetry Windows→Linux, 167 B | 851 ns | 789 ns |
  | Telemetry Linux→Windows, 16 B | 374 ns | 424 ns |

  - The 16-byte packet is about 50 ns slower, which is libsodium's fixed cost per call. Each telemetry tick also handles a 167-byte packet, so per tick both sides do the same work or less: Linux 1259 → 1215 ns, Windows 1225 → 1221 ns. At 70 ticks a second the difference is noise.
  - Built with -O2, as `compile.sh` does, the old code is slower still: frames are 4.2× faster with libsodium, and the 16-byte packet takes 413 ns old against 424 ns new.
  - Without `crypto::init()`, libsodium runs only its portable code, the worst case for a CPU without SSSE3 or AVX2. Frames and audio are still as fast as before or faster.
  - Connecting now costs one Argon2id on the viewer: 92 ms on this CPU. libsodium's "moderate" cost (256 MiB) would take 0.6 s, and "sensitive" (1 GiB) 3 s.
- **Tests:** `shared/tests/test_crypto.cpp` (GoogleTest, run by `ctest` when `libgtest-dev` is installed). The packet, HMAC and Argon2id vectors come from OpenSSL (Python's `cryptography`), not from libsodium. The tests also cover the nonce layout, round trips at every size from 1 to 300 bytes, rejection of every flipped bit, wrong keys and short packets, the cost limits, the `auth.key` format, and both sides of the handshake in one process.
- Tested:
  - The tests pass, also under ASan + UBSan.
  - `setup_auth` writes a 64-byte key with mode 0600.
  - The built `kallesync` with that key, against a stand-in viewer written in Python with OpenSSL. With the right password, Linux verified the HMAC and decrypted the login (PAM then refused the fake user, as expected), and the viewer decrypted the reply. With a wrong password, Linux rejected the HMAC, and the viewer couldn't decrypt the reply.
  - `kallesync` refuses old 32-byte keys, corrupt, truncated and over-long keys, and group-readable keys, each with its own message.
  - `compile.sh` builds with `-lsodium`.
  - Not tested: the Windows build. There's no Windows toolchain on the Linux machine. `windows/temp.cpp` type-checks with a small shim, and the CMake side uses the `unofficial-sodium::sodium` target from vcpkg's port.
