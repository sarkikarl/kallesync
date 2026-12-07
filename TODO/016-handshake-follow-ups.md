# 016 — Handshake follow-ups

**Area:** security · **Priority:** low

Left over from [015](done/015-handshake-hardening.md), which hardened the handshake.

## Problem
- **Offline guessing by someone posing as Linux.** A host on the LAN that answers the viewer's hello before the backend does (for example after ARP spoofing) gets a response sealed with a key made from the password. It can then guess the KalleSync password offline, at one Argon2id per guess (about 0.1 s). If it finds the password, it also gets the Linux login sealed inside. Someone who only listens can't do this any more: the one-time X25519 keys stop that.
- **Weak passwords.** That guessing is only as slow as the password is strong, and `setup_auth` accepts any non-empty password.
- **One login per run.** After a login, the backend stops listening for handshakes and streams to the viewer until it is stopped. Nothing notices when the viewer goes away, and a new viewer can't log in until `sudo systemctl restart kallesync`.
- **Lockout as denial of service.** Someone who can see the viewer's traffic can send wrong passwords from the viewer's address and keep it locked out. Such an attacker could also just drop the viewer's packets, but this is easier.
- **Frame chunk headers are in the clear.** A forged chunk spoils the frame it lands in, which is then dropped when it fails to decrypt.

## Proposed fix
- Use a PAKE (CPace, or OPAQUE so that Linux doesn't even hold a password-equivalent key), so neither side gets anything to guess against. libsodium has the building blocks (ristretto255) but no ready-made PAKE.
- Make `setup_auth` warn about short passwords.
- Notice a lost viewer (no telemetry for some seconds), end the session and go back to the handshake. Keep the lockouts across that.
- Authenticate chunk headers only if spoiled frames turn out to matter: it costs a MAC per 1400 bytes.
