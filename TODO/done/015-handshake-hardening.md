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

## Done
- **Handshake version 2** (`shared/crypto/handshake.hpp`) replaces the HMAC challenge/response. Old and new versions can't log in to each other: an old viewer gets a "wrong version" answer, and a new viewer says an old backend doesn't answer.
  - Every handshake packet starts with `KALLE`, the version and a type.
  - The hello is padded to 128 bytes, at least as large as any answer, so the backend can't be used to amplify traffic.
  - Linux's challenge also carries a one-time X25519 key, and so does the viewer's response. The handshake key is BLAKE2b, keyed with the password key, over the challenge, the Argon2id cost, both public keys and their X25519 shared secret. Someone who records a handshake can't test password guesses against it, as they could against the HMAC, and the session keys stay secret even if the password leaks later.
  - The viewer's Linux login and ports are sealed with the handshake key. Linux's status and config messages are sealed and numbered, so they can't be forged, replayed or reordered.
- **No more exit on a bad packet.** Junk, an old hello, a wrong password or a login PAM refuses are logged, and Linux waits for the next try. It exits only when stopped, on a startup error (no auth key, port taken), or when the screen size never comes (see [012](012-handshake-stdin-prompt.md)).
- **Unauthenticated hello.** It can't be authenticated (it is the first packet), but Linux now answers `winIp` only. Packets from other addresses are ignored. A challenge is valid for 30 s and for one response, and a repeated hello gets the same challenge until then.
- **Timeouts and no busy loops.**
  - Linux: the handshake socket has a 100 ms receive timeout (from 006).
  - Viewer (`windows/temp.cpp`):
    - The hello is sent up to 5 times, 1 s apart.
    - The response is sent again up to 3 times, 2 s apart, until Linux confirms it.
    - After that it waits up to 90 s from Linux's last message.
    - The socket has a 200 ms timeout, and `udpServerGet` (shared/) on Windows now treats `WSAETIMEDOUT` as "no data", not an error.
  - The viewer prints why it couldn't connect: wrong password with the attempts left, locked out with the time left, wrong version, no answer, PAM refused, no session, no screen. The message box now says to read the console.
- **Rate limit** (`linux/loginLimiter.h`). Two failed logins from an address within 5 minutes lock it out for 5 minutes. A failure is a wrong KalleSync password, or a Linux login PAM refuses. During a lockout, every handshake packet from that address gets a "locked out" answer with the time left. A successful login clears the count.
  - Packets that never reach a password check don't count: junk, or a response to a challenge the sender never received. So someone who forges the viewer's address can't lock it out without seeing its traffic.
  - At most 1024 addresses are tracked. A flood of failures from other addresses can't end a lockout early.
  - Lockouts are kept in memory, so restarting the backend clears them.
- **Frame metadata is gone.** The unauthenticated type-1 packet with the size and pixel format is no longer sent. The viewer reads the size from the JPEG after decrypting the frame (`tjDecompressHeader3`), at most 16384 per side.
  - New `shared/frame.h` holds the chunk format and the viewer's `frame::Assembler`, which:
    - checks every chunk header: type, frame number, chunk index and count, chunk length;
    - holds at most 4 frames of at most 32 MiB each;
    - gives up a frame that isn't complete within 1 s.
  - A forged chunk can only spoil the frame it lands in. The old code trusted the header, so a forged chunk count or index could write past the frame buffer.
  - Linux skips frames over 32 MiB.
- **Also added:**
  - **Replay protection on every stream.** The viewer drops frames, telemetry and audio packets that are older than the last one it accepted. Linux does the same for telemetry, which carries the keystrokes. Before, a recorded keystroke packet could be sent again and Linux would type it again.
  - **Source and size checks.** Every receiver checks the source address and the exact packet size before decrypting. The viewer's frame socket drops other addresses before they take room in its packet ring.
  - **Audio nonce reuse.** Linux's audio packet counter started at 0 for each audio-bridge connection, so a reconnecting bridge reused nonces with the same key. It now counts for the whole run.
  - **Wiping keys.** The viewer wipes the password key as soon as the handshake key is made. Both sides wipe the one-time keys, the handshake key and the login.
  - **Logging.** Log lines for ignored packets are rate-limited, so a flood can't fill the journal. A username is logged only if it is printable ASCII.
- **Speed:**
  - Frame reassembly, old code against `frame::Assembler` on the same chunk streams (GCC -O2): the new code takes 0.50–0.71× the time for frames from 150 KiB to 6 MiB, in order or shuffled. It no longer zero-fills the whole frame buffer for every frame.
  - Decoding a 2560x1440 JPEG: unchanged, 16.7 ms both. Keeping one TurboJPEG handle and reading the header cost nothing measurable.
- **Tests:**
  - `shared/tests/test_handshake.cpp`:
    - The handshake key and a sealed login match an independent implementation (Python: OpenSSL and hashlib).
    - Every input changes the key, and unusable X25519 keys are refused.
    - These are refused: a wrong password, changed responses, a login with another counter or stream, repeated or older server messages, and messages from another handshake.
  - `shared/tests/test_frame.cpp`: frames in order, in any order with repeats, interleaved; bad headers; a forged chunk count mid-frame; memory under forged frame starts; stale frames.
  - `linux/tests/test_login_limiter.cpp`: the lockout, separate addresses, success clearing the count, old failures forgotten, a flood of other addresses.
  - All pass, also under ASan + UBSan.
  - The built `kallesync`, with a scratch config and key, against a stand-in viewer in Python on loopback. All 15 checks pass:
    - An old hello gets "wrong version".
    - Junk, a hello from another address and a short hello get no answer.
    - A repeated hello gets the same challenge.
    - A wrong challenge echo gets no answer and isn't counted.
    - A wrong password gets "1 attempt left".
    - A used challenge gets no answer.
    - The right password, with a Linux user that doesn't exist: a sealed "logging in", then a sealed config with PAM's refusal and 0 attempts left.
    - A hello and a response during the lockout get "locked out, 300 s".
    - SIGTERM exits 0.
  - Not tested on Windows: there's no Windows toolchain on the Linux machine. All viewer sources type-check with clang against the MinGW-w64 headers, with MSVC's defines.
- Left for later: [016](../016-handshake-follow-ups.md).
