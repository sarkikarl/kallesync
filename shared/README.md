# shared/

Code that `linux/` and `windows/` both build. Both sides compile these files from here, so there is only one copy and the wire protocol can't drift apart between them.

| File | What it is |
|---|---|
| `protocol.h` | Wire structs and enums. A `static_assert` checks the size of every struct sent over the network. |
| `udpClient.h/.cpp`, `udpServer.h/.cpp` | UDP send/receive wrappers over Winsock and BSD sockets. |
| `crypto/` | Header-only crypto and the handshake, included as `"crypto/crypto.hpp"` and `"crypto/handshake.hpp"`. `setup_auth.cpp` is a Linux-only tool that `compile.sh` builds. |

How each side finds them:
- **CMake:** [CMakeLists.txt](CMakeLists.txt) here builds the `kallesync_shared` library, which both sides link. Linking it also puts this folder on the include path.
- **compile.sh (Linux):** passes `-I../shared`, compiles `../shared/*.cpp` and builds `setup_auth` from `../shared/crypto/`.

Code here uses `#ifdef _WIN32` where the platforms differ. Build both sides after changing anything in this folder.

These files are still separate on each side:
- `threadStructures.h/.cpp`: only the `SwapBuffer` template is the same on both sides. The globals around it are different.
- `config.h`, `kbm.h`, `audio.h`: same names, different contents.
