# 001 — Hard-coded IP addresses, ports and resolution

**Area:** linux, windows · **Priority:** high

## Problem
Network settings were compiled into the code, so anyone else had to edit source files and rebuild.

## Done
- **Linux config in the standard place.** `install.sh` sets up `/etc/kallesync/`:
  - `kallesync.conf` (`0644 root:root`), made from the `linux/kallesync.conf` template. It asks for the Windows IP.
  - `auth.key` (`0600 root:root`), made by running `setup_auth`, which asks for the password.
  - Existing files are kept, and files from older versions in `linux/` are moved there.
  - `kallesync` reads both from there, takes `--config FILE`, never writes its config, and refuses an `auth.key` that other users can access. `setup_auth` writes the key with mode `0600` by default.
- **Windows config file.** `windows/config.cpp` reads `settings.kalle` (`linuxIp`, handshake ports). If it is missing, the viewer asks for the Linux IP and writes the file.
- **Stream ports.** Windows picks three free ports and sends them in the handshake, and Linux picks a free telemetry port. The fixed 55059 / 55069 / 55079 / 55080 are gone.
- **Resolution.** Linux sends its screen size in the handshake, which is used for mouse scaling. The Windows viewer no longer has `RAW_WIDTH`/`RAW_HEIGHT`: it sizes its textures from each frame's metadata, so any Linux resolution renders, including a mode change mid-session.

## Left
- **Windows config location.** The viewer still reads `settings.kalle` from the folder it is started in. Under Visual Studio that is the project folder, not the folder holding the exe. The standard for a per-user app:
  - Use `%LOCALAPPDATA%\KalleSync\kallesync.conf` (the same name as the Linux file). Get the folder from `SHGetKnownFolderPath(FOLDERID_LocalAppData)` and create `KalleSync\` on first run. Use LocalAppData rather than roaming AppData, because the Linux IP belongs to this machine's network.
  - Portable mode: if a `kallesync.conf` exists next to the exe (`GetModuleFileNameW`), use that instead.
  - Don't write next to the exe otherwise. Under `Program Files`, normal users can't.
  - Migration: if the old `settings.kalle` is in the current folder and the new file doesn't exist yet, read it once and write the new file.
  - Secrets: the viewer stores none today (it asks for the password every run). If "remember password" is ever added, store it with DPAPI (`CryptProtectData`) or Credential Manager (`CredWriteW`), never in the settings file.
- **Unused keys.** `startMain` is read but never used. Older Linux files may also have `kbmRecvPort`, `audioPort` and `displayPort`, which are accepted and ignored. Remove them from the parser, or put `startMain` to use.
- **Linux binary location (optional).** `kallesync` still runs from the clone's `linux/` folder (`WorkingDirectory=` / `ExecStart=` in the service). The standard would be `/usr/local/bin/kallesync` plus `/usr/local/lib/kallesync/` for the audio bridge, which `launcher.cpp` finds relative to the binary. Then the clone could be deleted after installing.

## Done when
A fresh clone works on a different LAN without editing any `.cpp` file. **Met**: `install.sh` asks for the Windows IP, and the Windows viewer asks for the Linux IP. The items under "Left" are cleanup.
