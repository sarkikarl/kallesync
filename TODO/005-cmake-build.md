# 005 — Replace compile.sh / .vcxproj with CMake

**Area:** build · **Priority:** medium

## Problem
- `linux/compile.sh` uses paths relative to the current directory, so it only works when run from inside `linux/`.
- It rebuilds every file each time, and it deletes the `.o` files.
- It compiles with `-std=c++17 -O2` and no warnings.
- The Windows build depends on a hand-maintained `.vcxproj` and `C:\libjpeg-turbo64`.

## Proposed fix
- Add a top-level `CMakeLists.txt` with a `kallesync_shared` library (protocol, udp, crypto) and one target per platform: `kallesync` (Linux), `Kallesync` (Windows), `kallesync-audio` (userside) and `setup_auth`.
- Add `CMakePresets.json` with debug / release / asan presets.
- Get libjpeg-turbo through vcpkg (`vcpkg.json`) on Windows.
- Turn on warnings: `-Wall -Wextra` / `/W4`.
- kmscap already builds with CMake (`linux/kmscap/CMakeLists.txt`, `CMakePresets.json`). Bring it in with `add_subdirectory`. It stays a separate GPL program, so no KalleSync target may include `kmscap/src` or link its code. `kmscap/tools/check_license_boundary.sh` already checks this for kmscap's MIT client; extend it to the KalleSync targets.
- Keep `compile.sh` until the CMake build is proven on both sides.
