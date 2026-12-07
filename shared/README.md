# shared/

Code that `linux/` and `windows/` both build. Both sides compile these files from here, so there is only one copy and the wire protocol can't drift apart between them.

| File | What it is |
|---|---|
| `protocol.h` | Wire structs and enums. A `static_assert` checks the size of every struct sent over the network. |
| `udpClient.h/.cpp`, `udpServer.h/.cpp` | UDP send/receive wrappers over Winsock and BSD sockets. |
| `frame.h` | Video frames on the wire: Linux splits each encrypted frame into 1400-byte chunks, and the viewer's `frame::Assembler` puts them back together. It checks every chunk header and holds at most 4 frames. |
| `crypto/` | The crypto (thin wrappers over libsodium: ChaCha20-Poly1305 packets, Argon2id auth key) and the handshake (version 2: one-time X25519 keys, a BLAKE2b handshake key, the wire structs), included as `"crypto/crypto.hpp"` and `"crypto/handshake.hpp"`. `setup_auth.cpp` is a Linux-only tool that writes `auth.key`. |
| `tests/` | GoogleTest tests for `crypto/` and `frame.h`, run by `ctest`. |

How each side finds them:
- **CMake:** [CMakeLists.txt](CMakeLists.txt) here builds the `kallesync_shared` library, which both sides link. Linking it also puts this folder on the include path and links libsodium (vcpkg on Windows, `libsodium-dev` on Linux).
- **compile.sh (Linux):** passes `-I../shared`, compiles `../shared/*.cpp`, links `-lsodium` and builds `setup_auth` from `../shared/crypto/`.

Call `crypto::init()` once at startup, before any other crypto function: it lets libsodium pick the fastest code for the CPU.

Code here uses `#ifdef _WIN32` where the platforms differ. Build both sides after changing anything in this folder.

These files are still separate on each side:
- `threadStructures.h/.cpp`: only the `SwapBuffer` template is the same on both sides. The globals around it are different.
- `config.h`, `kbm.h`, `audio.h`: same names, different contents.
