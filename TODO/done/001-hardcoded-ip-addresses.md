# 001 — Hard-coded IP addresses, ports and resolution

**Area:** linux, windows · **Priority:** high

## Problem
Network settings were compiled into the code, so anyone else had to edit source files and rebuild:
- `linux/config.cpp`: `winIp = "192.168.1.101"` and all ports (55059, 55069, 55070, 55071, 55079, 55080).
- `windows/config.cpp`: `linuxIP = "192.168.1.69"` and the handshake ports.
- `windows/Kallesync.cpp`: `RAW_WIDTH`/`RAW_HEIGHT = 1920x1080`.

## Done
- **Linux install, standard layout.** `install.sh` sets everything up, so the clone isn't needed afterwards:
  - `/etc/kallesync/kallesync.conf` (`0644`), made from the `linux/kallesync.conf` template. It asks for the Windows IP.
  - `/etc/kallesync/auth.key` (`0600 root:root`), made by running `setup_auth`, which asks for the password.
  - Binaries in `/usr/local/bin/kallesync`, `/usr/local/libexec/kallesync/audio` (`0750 root:kallesync`) and `/usr/local/sbin/kallesync-setup-auth`. The service runs the installed copy.
  - Existing settings and keys are kept. Files from older versions in `linux/` are moved over. Running it again installs freshly built programs and restarts the service if it is running.
- **Linux backend.**
  - Reads `/etc/kallesync/`, takes `--config FILE`, and never writes its config.
  - Refuses an `auth.key` that other users can access.
  - Checks the key at startup.
  - Bad lines are reported with line numbers.
  - `launcher.cpp` finds the audio bridge next to the binary (clone, `start.sh`) or in libexec (installed).
- **Windows config.**
  - `%LOCALAPPDATA%\KalleSync\kallesync.conf`. A `kallesync.conf` next to the exe wins (portable mode).
  - If the file is missing, the viewer asks for the Linux IP and writes it.
  - An old `settings.kalle` in the current folder is copied over once.
  - The viewer stores no secrets: it asks for the password every run.
- **Stream ports.** Windows picks three free ports and sends them in the handshake, and Linux picks a free telemetry port. The fixed 55059 / 55069 / 55079 / 55080 are gone. Linux keeps Windows' ports at 0 until the handshake sets them.
- **Resolution.** Linux sends its screen size in the handshake, which is used for mouse scaling. The Windows viewer sizes its textures from each frame's metadata, so any Linux resolution renders, including a mode change mid-session.
- **Unused keys.** `startMain` was never used and is removed. Old `kbmRecvPort` / `audioPort` / `displayPort` / `startMain` lines get a "no longer used" note.

Not done, on purpose: per-key CLI flags (`--win-ip`, `--port-base`). Editing the settings file covers it, and Linux has `--config`.

If "remember password" is ever added to the viewer, store it with DPAPI (`CryptProtectData`) or Credential Manager (`CredWriteW`), never in the settings file.

## Done when
A fresh clone works on a different LAN without editing any `.cpp` file. **Met.**
