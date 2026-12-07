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

## Done
- Top-level `CMakeLists.txt`. `kallesync_shared` (shared/: protocol, UDP, crypto) is linked by both sides. Each platform builds only its own side:
  - Linux (`linux/CMakeLists.txt`): `kallesync`, `kallesync-audio` and `setup_auth`, plus kmscap through `add_subdirectory` (off with `-DKALLESYNC_BUILD_KMSCAP=OFF`).
  - Windows (`windows/CMakeLists.txt`): the `kallesync_viewer_core` library and the `Kallesync` exe (`Kallesync.cpp` + `Kallesync.rc`). The library split lets a Qt front end or tests link the viewer code.
- Every program lands in `build/<preset>/bin`. `install.sh --build-dir ../build/linux-release` installs from there.
- `CMakePresets.json`: `linux-debug`, `linux-release`, `linux-asan` (ASan + UBSan), `windows-debug` and `windows-release`. The Windows presets use MSVC + Ninja and the vcpkg toolchain from `VCPKG_ROOT`.
- `vcpkg.json` (manifest mode, versions pinned with `builtin-baseline`) provides libjpeg-turbo on Windows, with its `turbojpeg` feature: the TurboJPEG API, which brings zlib and libspng along. The `x64-windows-static-md` triplet links them into the exe, so no DLL needs copying. Linux uses the system packages through pkg-config.
- Warnings: `-Wall -Wextra` / `/W4` on KalleSync's targets. On MSVC also `/permissive-` and `/sdl`, as in the old project, and `/utf-8`.
- License boundary: `check_license_boundary.sh --kallesync` checks every KalleSync source (no include under `kmscap/src`, no GPL-marked file, only MIT-marked kmscap headers) and every KalleSync binary (no `kmscap::` symbols). It runs as the `kallesync_license_boundary` test. Verified to fail on a planted server include and on a binary with server code.
- kmscap's own `license_boundary` test now reads `compile_commands.json` from the top build folder, so it also works when kmscap is built from here. Its `nm | grep -q` symbol check could miss a match under `pipefail`; fixed.
- The library `#pragma comment(lib, ...)` lines are gone (the `turbojpeg.lib` one would break under CMake). The libraries are linked in CMake.
- Built on Linux (all presets, `ctest` passes) and on Windows in Visual Studio (Open Folder, `windows-release`).
- `compile.sh` stays until the CMake build is proven on both sides: see [014](../014-remove-compile-sh.md).
