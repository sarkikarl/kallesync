# 008 — Windows project cleanup

**Area:** windows · **Priority:** low

- `Kallesync.vcxproj` lists `crypto\handshake.hpp` (relative to `windows/`), but that file does not exist. The real one is `..\crypto\handshake.hpp`, which is already listed. Remove the stale entry.
- `windows/key_manager.hpp` includes `chacha20_poly1305.hpp`, which is not in `windows/`. The file is not in the project and seems to be left over from `archive/chacha20testingold`. Delete it, or move it to `archive/`.
- `windows/rolling_key.hpp` and `windows/swapPoint.h`: check whether they are still used.
- libjpeg-turbo is hard-coded to `C:\libjpeg-turbo64\include` (see [005](005-cmake-build.md)).
- Filename typos to fix in one rename commit: `VeiwportTracking` → `ViewportTracking`, `Telementry` → `Telemetry`. Update the includes and the vcxproj at the same time.
- `windows/audio.cpp` includes `"Audio.h"` but the file is `audio.h`. This only works because Windows is case-insensitive.
