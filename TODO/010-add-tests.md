# 010 — Add tests

**Area:** both · **Priority:** low

KalleSync itself has no automated tests (kmscap has its own GoogleTest suite in `linux/kmscap/tests/`). Start with the parts that don't need root, a screen or a network connection:
- **crypto:** SHA-256 / HMAC-SHA256 / ChaCha20-Poly1305 against RFC test vectors; check that encrypt→decrypt round-trips and that a flipped bit fails to decrypt.
- **protocol:** round-trip `ipToInt` / `IntToIp`. (The sizes of the packed wire structs are already checked by `static_assert`s in `shared/protocol.h`.)
- **handshake:** a loopback test with both sides in one process.
- **settings files:** the Linux and Windows parsers (bad values, unknown keys, CRLF, comments).

Use GoogleTest through CMake: `enable_testing()` is already on, and kmscap uses GoogleTest too. Tests can link `kallesync_shared` (protocol, UDP, crypto) and, on Windows, `kallesync_viewer_core`.
