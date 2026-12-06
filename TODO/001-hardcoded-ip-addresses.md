# 001 — Hard-coded IP addresses, ports and resolution

**Area:** linux, windows · **Priority:** high

## Problem
Network settings were compiled into the code, so anyone else had to edit source files and rebuild.

## Done
- **Linux config file.** `linux/config.cpp` reads `settings.kalle` (`winIp`, handshake ports) and creates it with the defaults on first run.
- **Windows config file.** `windows/config.cpp` reads `settings.kalle` (`linuxIp`, handshake ports). If it is missing, the viewer asks for the Linux IP and writes the file.
- **Stream ports.** Windows picks three free ports and sends them in the handshake, and Linux picks a free telemetry port. The fixed 55059 / 55069 / 55079 / 55080 are gone.
- **Resolution.** Linux sends its screen size in the handshake, which is used for mouse scaling. The Windows viewer no longer has `RAW_WIDTH`/`RAW_HEIGHT`: it sizes its textures from each frame's metadata, so any Linux resolution renders, including a mode change mid-session.

## Left
- **CLI overrides.** `--win-ip` / `--port-base` (or `--config <path>`) are not implemented. Linux `main` ignores `argv`.
- **Unused keys in the Linux file.** `kbmRecvPort`, `audioPort` and `displayPort` are written to `settings.kalle`, but the handshake replaces them, so editing them does nothing. `startMain` is read but never used. Remove these keys or put them to use.
- **Config path is relative.** Both sides open `settings.kalle` from the current folder.
  - Linux: the service (`WorkingDirectory=`) and `start.sh` both run in `linux/`, so this works there. Running `./kallesync` from any other folder quietly creates a new default file in that folder.
  - Windows: the file goes wherever the exe is started from. Under Visual Studio that is the project folder, not the folder holding the exe.
  - Fix: look up the file next to the executable (`/proc/self/exe` on Linux, `GetModuleFileNameA` on Windows), or take a `--config` path. `auth.key` on Linux has the same problem (see the comment in `start.sh`).

## Done when
A fresh clone works on a different LAN without editing any `.cpp` file. **Met**: only `settings.kalle` needs editing. The items under "Left" are cleanup.
