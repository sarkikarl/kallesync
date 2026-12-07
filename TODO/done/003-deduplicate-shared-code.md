# 003 — Move duplicated code into shared/

**Area:** linux, windows · **Priority:** medium

## Problem
`linux/` and `windows/` each have their own copy of several files. If they drift apart, the wire protocol breaks without any error.

| File | Status |
|---|---|
| `udpClient.h/.cpp` | identical |
| `udpServer.h/.cpp` | identical |
| `protocol.h` | 3 differences: `sscanf` vs `sscanf_s`, a comment on `AppErr` (Linux only), and a `CursorInfo` struct (Windows only, unused there: its comment says it is for `Controls.h`, which is Linux code) |
| `threadStructures.h/.cpp` | partly shared (~17 / 33 lines differ) |
| `config.h`, `kbm.h`, `audio.h` | same names, different contents: platform-specific, leave them |

## Proposed fix
1. Move the identical files into `shared/` first and add `shared/` to the include path on both sides (`compile.sh` `-I../shared`, and AdditionalIncludeDirectories in the vcxproj).
2. Make `protocol.h` one file: use `#ifdef _WIN32` for the `sscanf_s` line, or parse without `sscanf`. Drop the unused `CursorInfo`.
3. Add `static_assert(sizeof(Struct) == N)` for every packed wire struct so a mismatch fails at compile time.
4. Build and test both sides after each step.

## Done
- `udpClient.h/.cpp`, `udpServer.h/.cpp` and `protocol.h` are in `shared/`.
  - Linux: `compile.sh` adds `-I../shared` and compiles `../shared/udp*.cpp`. Their `.o` files go in `linux/`, never in `shared/`. `setup_vscode.sh` adds `../shared` for IntelliSense.
  - Windows: the `.vcxproj` and `.filters` point at `..\shared\`. Every configuration has `$(ProjectDir)..\shared` in AdditionalIncludeDirectories.
- `protocol.h` is one file: `sscanf_s` under `#ifdef _WIN32`, `sscanf` otherwise. `CursorInfo` is removed. The `AppErr` comment stays.
- Every packed wire struct has a size `static_assert`: `KbmData` 155, `WinState` 12, `LinuxState` 16, `ToLinux` 167, `FromLinux` 16, `LoginRequest` 192, `LoginResponse` 2.
- `compile.sh` now stops with an error when a source file is missing. Before, it printed a warning and the build failed later at link time.
- `threadStructures` stays per platform. Only the `SwapBuffer` template is common; the globals around it differ. It can move once [005](../005-cmake-build.md) adds a shared library.
