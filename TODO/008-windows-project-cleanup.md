# 008 — Windows project cleanup

**Area:** windows · **Priority:** low

- `Kallesync.vcxproj` and `.vcxproj.filters` list `crypto\handshake.hpp` (relative to `windows/`), but that file does not exist. The real one is `..\shared\crypto\handshake.hpp`, which is already listed. Remove the stale entry.
- Unused files, not included by any source file:
  - `windows/key_manager.hpp`. It includes `chacha20_poly1305.hpp`, which no longer exists anywhere (it was in the deleted `archive/`). Not in the project.
  - `windows/rolling_key.hpp`. Not in the project.
  - `windows/swapPoint.h`. Listed in the project.

  Delete all three, and remove `swapPoint.h` from the vcxproj.
- libjpeg-turbo:
  - Only the include folder is set (`C:\libjpeg-turbo64\include`, x64 configurations only). `AdditionalLibraryDirectories` is empty, so linking `turbojpeg.lib` depends on machine-wide setup.
  - `turbojpeg.dll` must be on `PATH` or copied next to the exe.
  - Fix with vcpkg (see [005](005-cmake-build.md)), or at least add `C:\libjpeg-turbo64\lib` and a post-build copy of the DLL.
- The Win32 configurations have no libjpeg-turbo path and use a different C++ standard (C++20 vs C++17). Remove them, or set them up like x64.
- Filename typos to fix in one rename commit: `VeiwportTracking` → `ViewportTracking`, `Telementry` → `Telemetry`. Update the includes and the vcxproj at the same time.
- `windows/audio.cpp` includes `"Audio.h"` but the file is `audio.h`. This only works because Windows is case-insensitive.
