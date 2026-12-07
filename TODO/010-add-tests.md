# 010 — Add tests

**Area:** both · **Priority:** low

KalleSync's own tests cover crypto, the handshake and frame reassembly (`shared/tests/`), and the login lockout and screen-size wait (`linux/tests/`). kmscap has its own GoogleTest suite in `linux/kmscap/tests/`. Next, the parts that don't need root, a screen or a network connection:
- ~~**crypto:** SHA-256 / HMAC-SHA256 / ChaCha20-Poly1305 against RFC test vectors; check that encrypt→decrypt round-trips and that a flipped bit fails to decrypt.~~ Done in [007](done/007-auth-key-weak-kdf.md): `shared/tests/test_crypto.cpp`, which also sets up GoogleTest for the other tests.
- **protocol:** round-trip `ipToInt` / `IntToIp`. (The sizes of the packed wire structs are already checked by `static_assert`s in `shared/protocol.h`.)
- **handshake:** ~~both sides in one process~~ Done in [015](done/015-handshake-hardening.md): `shared/tests/test_handshake.cpp` (crypto, against an independent implementation), `test_frame.cpp`, and `linux/tests/` for the lockout and the screen-size wait. Still missing: the UDP exchange itself. `linux/handshake.cpp` was tested against a stand-in viewer in Python that isn't in the repo, and `windows/temp.cpp` isn't tested.
- **settings files:** the Linux and Windows parsers (bad values, unknown keys, CRLF, comments).

Use GoogleTest through CMake: `enable_testing()` is already on, and kmscap uses GoogleTest too. Tests can link `kallesync_shared` (protocol, UDP, crypto) and, on Windows, `kallesync_viewer_core`.

wait for 016-handshake-follow-ups.md

