# shared/

Planned home for code used by both `linux/` and `windows/`. It is empty for now, so both sides keep their own copies and build exactly as before.

Candidates to move here (see [TODO/003](../TODO/003-deduplicate-shared-code.md) and [TODO/004](../TODO/004-crypto-folder-duplicated.md)):

| File | Linux vs Windows |
|---|---|
| `udpClient.h/.cpp`, `udpServer.h/.cpp` | identical |
| `protocol.h` | 3 differences: `sscanf` vs `sscanf_s`, a comment, and a `CursorInfo` struct only in the Windows copy |
| `threadStructures.h/.cpp` | partly shared |
| `crypto/` | Windows uses the root `crypto/`, Linux its own copy in `linux/crypto/` |

`config.h`, `kbm.h` and `audio.h` have the same names on both sides but different contents, so they stay where they are.
