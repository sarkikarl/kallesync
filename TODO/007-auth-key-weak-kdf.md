# 007 — auth.key is unsalted SHA-256 of the password

**Area:** security · **Priority:** medium

## Problem
`crypto::derive_auth_key()` stores `SHA256(password)` in `auth.key` (see `shared/crypto/crypto.hpp`). That is fast to brute-force, and the lack of a salt means identical passwords give identical keys. Anyone who can read `auth.key`, or who records a handshake (challenge + HMAC response), can guess passwords offline.

Other handshake notes:
- The `KALLE` hello is not authenticated. Any host on the LAN can start a handshake, and Linux sends replies to the configured `winIp`, not to the sender.
- The handshake `while (!udpServerGet(...))` loops have no timeout. On Windows, the wait for the challenge (`temp.cpp`, step 2) spins without sleeping.
- The per-frame metadata packet (type 1: width, height, pixel format) is sent unencrypted and unauthenticated. Any host on the LAN can send a fake one, and Windows sizes its decode buffer and textures from it.

## Proposed fix
- Use a slow, salted KDF (Argon2id or PBKDF2-HMAC-SHA256 with a high iteration count). Store `salt || key` in `auth.key` and send the salt in the challenge.
- ~~Make `auth.key` readable by root only (`chmod 600`) in `install.sh`.~~ Done: it lives in `/etc/kallesync/auth.key` with mode `0600`, and `kallesync` refuses a key other users can read (see TODO 001).
- Add handshake timeouts and rate-limit failed attempts.
- Move the frame metadata into the encrypted frame blob, or authenticate it with the capture key.
