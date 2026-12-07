# 010 — Add tests

**Area:** both · **Priority:** low

KalleSync's own tests cover only crypto so far (`shared/tests/`; kmscap has its own GoogleTest suite in `linux/kmscap/tests/`). Next, the parts that don't need root, a screen or a network connection:
- ~~**crypto:** SHA-256 / HMAC-SHA256 / ChaCha20-Poly1305 against RFC test vectors; check that encrypt→decrypt round-trips and that a flipped bit fails to decrypt.~~ Done in [007](done/007-auth-key-weak-kdf.md): `shared/tests/test_crypto.cpp`, which also sets up GoogleTest for the other tests.
- **protocol:** round-trip `ipToInt` / `IntToIp`. (The sizes of the packed wire structs are already checked by `static_assert`s in `shared/protocol.h`.)
- **handshake:** a loopback test with both sides in one process. The crypto half is in `test_crypto.cpp`; the UDP exchange in `windows/temp.cpp` and `linux/main.cpp` isn't tested yet.
- **settings files:** the Linux and Windows parsers (bad values, unknown keys, CRLF, comments).

Use GoogleTest through CMake: `enable_testing()` is already on, and kmscap uses GoogleTest too. Tests can link `kallesync_shared` (protocol, UDP, crypto) and, on Windows, `kallesync_viewer_core`.
