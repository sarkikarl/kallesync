# 014 — Remove compile.sh once the CMake build is proven

**Area:** build · **Priority:** low

`linux/compile.sh` and `linux/CMakeLists.txt` list the same sources, so a new file has to be added to both. [005](005-cmake-build.md) kept `compile.sh` until the CMake build has been used for real on both sides.

## Proposed fix
Once a Windows build from the `windows-release` preset has connected to a Linux backend built and installed with `linux-release` (`sudo ./install.sh --build-dir ../build/linux-release`):
- Delete `compile.sh`.
- Make `install.sh` use `../build/linux-release` by default. (`start.sh` in the repository root already builds with CMake and installs that build.)
- Update the README quick start and Development sections. `setup_vscode.sh` can go too: CMake writes `compile_commands.json`, which VS Code's C/C++ extension can read.

## Done
- Condition met on 2026-12-07: `Kallesync.exe` from `build/windows-release` (MSVC, Release) logged in to `kallesync` built with `linux-release` and installed by `./start.sh`, which is byte-identical to `build/linux-release/bin/kallesync`. Video, audio and input ran.
- Deleted `linux/compile.sh` and `linux/setup_vscode.sh`.
- `install.sh` installs from `build/linux-release` by default; `--build-dir FOLDER` picks another build. It stops with the build commands if the folder has no `bin/`. Before, a missing compile.sh build only gave warnings.
- The launcher no longer looks for `userside/audio` next to the binary, compile.sh's layout. It runs `kallesync-audio` from the same `bin/` folder, or the installed bridge.
- README: the quick start builds by hand with the CMake preset instead of compile.sh, and lists `build-essential` and `cmake` as dependencies (CMake's default generator needs `make`). The Development section says how to point VS Code at `compile_commands.json`. The comments that named compile.sh (`setup_auth.cpp`, `kmscapture.cpp`, `linux/CMakeLists.txt`, `shared/README.md`) are updated.
- `.gitignore` still lists the binaries compile.sh wrote into `linux/`, so old ones in an existing clone stay out of `git status`.
- Tested: the default and `--build-dir` paths, a folder without `bin/`, and bad arguments, run from the argument block of `install.sh`. The whole install wasn't run, because it needs root.
