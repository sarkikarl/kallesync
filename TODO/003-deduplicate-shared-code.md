# 003 — Move duplicated code into shared/

**Area:** linux, windows · **Priority:** medium

## Problem
`linux/` and `windows/` each have their own copy of several files. If they drift apart, the wire protocol breaks without any error.

| File | Status |
|---|---|
| `udpClient.h/.cpp` | identical |
| `udpServer.h/.cpp` | identical |
| `protocol.h` | 1 line differs: `sscanf` vs `sscanf_s` |
| `threadStructures.h/.cpp` | partly shared (~17 / 33 lines differ) |
| `config.h`, `kbm.h`, `audio.h` | platform-specific, review |

## Proposed fix
1. Move the identical files into `shared/` first and add `shared/` to the include path on both sides (`compile.sh` `-I../shared`, and AdditionalIncludeDirectories in the vcxproj).
2. Make `protocol.h` one file: use `#ifdef _WIN32` for the `sscanf_s` line, or parse without `sscanf`.
3. Add `static_assert(sizeof(Struct) == N)` for every packed wire struct so a mismatch fails at compile time.
4. Build and test both sides after each step.
