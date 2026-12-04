# 010 — Add tests

**Area:** both · **Priority:** low

There are no automated tests. Start with the parts that don't need root, a screen or a network connection:
- **crypto:** SHA-256 / HMAC-SHA256 / ChaCha20-Poly1305 against RFC test vectors; check that encrypt→decrypt round-trips and that a flipped bit fails to decrypt.
- **protocol:** `static_assert` the sizes of packed wire structs; round-trip `ipToInt` / `IntToIp`.
- **handshake:** a loopback test with both sides in one process.

Use GoogleTest or Catch2 through CMake (see [005](005-cmake-build.md)).
