# shared/

Planned home for code used by both `linux/` and `windows/`. It is empty for now, so both sides keep their own copies and build exactly as before.

Candidates to move here (see [TODO/003](../TODO/003-deduplicate-shared-code.md)):

| File | Linux vs Windows |
|---|---|
| `udpClient.h/.cpp`, `udpServer.h/.cpp` | identical |
| `protocol.h` | 1 line differs (`sscanf` vs `sscanf_s`) |
| `threadStructures.h/.cpp`, `config.h` | partly shared |
| `crypto/` (repo root) | already shared |
