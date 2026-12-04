# 005 — Replace compile.sh / .vcxproj with CMake

**Area:** build · **Priority:** medium

## Problem
- `linux/compile.sh` uses paths relative to the current directory, so it only works when run from inside `linux/`.
- It rebuilds every file each time, and it deletes the `.o` files.
- It compiles with `-std=c++17 -O2` and no warnings.
- The Windows build depends on a hand-maintained `.vcxproj` and `C:\libjpeg-turbo64`.
- `crypto/setup_auth.cpp` has no build step at all.

## Proposed fix
- Add a top-level `CMakeLists.txt` with a `kallesync_shared` library (protocol, udp, crypto) and one target per platform: `kallesync` (Linux), `Kallesync` (Windows), `kallesync-audio` (userside) and `setup_auth`.
- Add `CMakePresets.json` with debug / release / asan presets.
- Get libjpeg-turbo through vcpkg (`vcpkg.json`) on Windows.
- Turn on warnings: `-Wall -Wextra` / `/W4`.
- Keep `compile.sh` until the CMake build is proven on both sides.
