# 013 — Unused ALSA code and snd-aloop module

**Area:** linux · **Priority:** low

Audio now comes from the PulseAudio/PipeWire monitor through `userside/audio` (libpulse-simple), so the older ALSA loopback path is left over:
- `linux/SetSettings.cpp`: `getAudioDeviceInfo()` opens an ALSA device but is never called. It is the only ALSA code, so `-lasound` in `compile.sh` and `libasound2-dev` in the README exist only for it. `AudioInfo` (in both `linux/protocol.h` and `windows/protocol.h`) is only used by it.
- The `snd-aloop` kernel module is loaded by `kallesync.service` (`ExecStartPre=/sbin/modprobe snd-aloop`), `start.sh` and `install.sh` (`/etc/modules-load.d/snd-aloop.conf`), but nothing reads from the loopback device.
- `AppConfig::linIp` is set from `getLocalIP()` but never read.

## Proposed fix
Confirm audio still works without the module (`sudo modprobe -r snd-aloop`, then connect), then:
- Delete `getAudioDeviceInfo()`, `AudioInfo` (both copies), `linIp` and `getLocalIP()`. Remove `-lasound` from `compile.sh` and `libasound2-dev` from the README.
- Drop the `modprobe` from the service and `start.sh`. Have `install.sh` remove `/etc/modules-load.d/snd-aloop.conf` if it created it.
