# 014 — Remove compile.sh once the CMake build is proven

**Area:** build · **Priority:** low

`linux/compile.sh` and `linux/CMakeLists.txt` list the same sources, so a new file has to be added to both. [005](done/005-cmake-build.md) kept `compile.sh` until the CMake build has been used for real on both sides.

## Proposed fix
Once a Windows build from the `windows-release` preset has connected to a Linux backend built and installed with `linux-release` (`sudo ./install.sh --build-dir ../build/linux-release`):
- Delete `compile.sh`.
- Make `install.sh` use `../build/linux-release` by default. (`start.sh` in the repository root already builds with CMake and installs that build.)
- Update the README quick start and Development sections. `setup_vscode.sh` can go too: CMake writes `compile_commands.json`, which VS Code's C/C++ extension can read.
