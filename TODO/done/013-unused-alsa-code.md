# 013 — Unused ALSA code and snd-aloop module

**Area:** linux · **Priority:** low

Audio now comes from the PulseAudio/PipeWire monitor through `userside/audio` (libpulse-simple), so the older ALSA loopback path is left over:
- `linux/SetSettings.cpp`: `getAudioDeviceInfo()` opens an ALSA device but is never called. It is the only ALSA code, so `-lasound` in `compile.sh` and `libasound2-dev` in the README exist only for it. `AudioInfo` (in `shared/protocol.h`) is only used by it.
- The `snd-aloop` kernel module is loaded by `kallesync.service` (`ExecStartPre=/sbin/modprobe snd-aloop`) and `install.sh` (`/etc/modules-load.d/snd-aloop.conf`), but nothing reads from the loopback device.
- `AppConfig::linIp` is set from `getLocalIP()` but never read.

## Proposed fix
Confirm audio still works without the module (`sudo modprobe -r snd-aloop`, then connect), then:
- Delete `getAudioDeviceInfo()`, `AudioInfo`, `linIp` and `getLocalIP()`. Remove `-lasound` from `compile.sh` and `libasound2-dev` from the README.
- Drop the `modprobe` from the service. Have `install.sh` remove `/etc/modules-load.d/snd-aloop.conf` if it created it.

## Done
- Deleted `linux/SetSettings.cpp` and `SetSettings.h`, which held only `getAudioDeviceInfo()` and `getLocalIP()`. `getLocalIP()` also returned a pointer to a buffer that had already gone out of scope. Deleted `AudioInfo` (`shared/protocol.h`) and `AppConfig::linIp`. `config.cpp` now includes `protocol.h` itself (it used to get it through `SetSettings.h`).
- No ALSA left: `find_package(ALSA)` and `ALSA::ALSA` are gone from `linux/CMakeLists.txt`, and `libasound2-dev` from the README. `kallesync` no longer links libasound.
- `kallesync.service` no longer runs `modprobe snd-aloop`. `install.sh` removes `/etc/modules-load.d/snd-aloop.conf` if it holds only the `snd-aloop` line older versions wrote, and keeps a file with anything else in it. A module that is already loaded stays until the next reboot; `install.sh` says so.
- The premise was only partly true: on the author's machine the snd-aloop card was the default sink, and the only one (the HDMI monitor has no speakers, so all its audio profiles are unavailable). The audio bridge records `@DEFAULT_MONITOR@`, so KalleSync was reading the loopback card's monitor.
- The module can't be unloaded while PipeWire holds it, and `modprobe -r` needs root. So the "no sound card" case was tested on a separate PipeWire 1.6.2 + WirePlumber 0.5.13 instance with every device monitor turned off. pipewire-pulse's `module-always-sink` then adds "Dummy Output" as the default sink. A 440 Hz sine played to the default sink was recorded from `@DEFAULT_MONITOR@` through libpulse-simple, the same calls the bridge uses, at RMS 5656.4 (5656.9 sent). So on a machine with no sound output, audio keeps working without the module.
- Not tested: the real machine after a reboot without snd-aloop.
- A clean Release build (`-Wall -Wextra`) passes `ctest` (66 tests). `install.sh`'s snd-aloop step was run against test files: the one-line file is removed, a file with options is kept, and a missing file is skipped.
