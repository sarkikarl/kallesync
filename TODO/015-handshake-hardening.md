# 015 — Harden the handshake: hello, timeouts, rate limit, frame metadata

**Area:** security · **Priority:** medium

Split out of [007](done/007-auth-key-weak-kdf.md), which fixed the weak auth key.

## Problem
- The `KALLE` hello is not authenticated. Any host on the LAN can start a handshake, and Linux sends replies to the configured `winIp`, not to the sender.
- Linux exits after any failed handshake, including a hello that doesn't match ("unexpected hello packet — aborting", then "Handshake failed — exiting"). systemd restarts it 5 s later (`Restart=on-failure`), so any host on the LAN can keep the backend down by sending a bad packet every few seconds.
- The handshake `while (!udpServerGet(...))` loops have no timeout. On Windows, the wait for the challenge (`windows/temp.cpp`, step 2) spins without sleeping.
- Failed attempts aren't rate-limited. Each wrong guess costs an attacker one Argon2id (about 0.1 s), and a live guess costs one round trip.
- The per-frame metadata packet (type 1: width, height, pixel format) is sent unencrypted and unauthenticated. Any host on the LAN can send a fake one, and Windows sizes its decode buffer and textures from it.

## Proposed fix
- Ignore a bad hello or a failed HMAC and keep waiting, instead of exiting.
- Add handshake timeouts on both sides. Sleep, or block with a timeout, in the Windows wait for the challenge.
- Rate-limit failed attempts, for example with a growing delay after each failed HMAC.
- Move the frame metadata into the encrypted frame blob, or authenticate it with the capture key.
