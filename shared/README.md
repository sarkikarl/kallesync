# shared/

Code that `linux/` and `windows/` both build. Both sides compile these files from here, so there is only one copy and the wire protocol can't drift apart between them.

| File | What it is |
|---|---|
| `protocol.h` | Wire structs and enums. A `static_assert` checks the size of every struct sent over the network. |
| `udpClient.h/.cpp`, `udpServer.h/.cpp` | UDP send/receive wrappers over Winsock and BSD sockets. |

How each side finds them:
- **Linux:** `compile.sh` passes `-I../shared` and compiles `../shared/*.cpp`.
- **Windows:** `Kallesync.vcxproj` lists the files as `..\shared\...`, and every configuration has `$(ProjectDir)..\shared` in AdditionalIncludeDirectories.

Code here uses `#ifdef _WIN32` where the platforms differ. Build both sides after changing anything in this folder.

These files are still separate on each side:
- `threadStructures.h/.cpp`: only the `SwapBuffer` template is the same on both sides. The globals around it are different.
- `config.h`, `kbm.h`, `audio.h`: same names, different contents.
- `crypto/`: two copies for now, see [TODO/004](../TODO/004-crypto-folder-duplicated.md).
