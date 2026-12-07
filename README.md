# KalleSync

Remote desktop for your own LAN: a Linux machine streams its screen and audio to a Windows viewer, and the Windows side sends keyboard and mouse input back. All traffic after login is encrypted, except a small header on each video frame that carries its size.

> **Status:** work in progress. It works on the author's setup. Known issues and planned work are in [TODO/](TODO/).

## Features
- **Screen streaming.** KMS/DRM capture through the bundled [kmscap](linux/kmscap/) server (cursor included, works under Wayland and Xorg), JPEG compression with libjpeg-turbo, UDP transport. The viewer follows resolution changes.
- **Audio streaming.** Whatever is playing on Linux, taken from the default output's monitor through PulseAudio (or PipeWire's PulseAudio server). A small bridge runs as the logged-in user and hands the sound to the root backend over a Unix socket. Windows plays it through WASAPI.
- **Input.** Windows captures the keyboard and mouse with low-level hooks and sends Linux key codes. Linux injects them through two virtual `uinput` devices: a keyboard and an absolute pointer.
- **Authentication.** A shared password (Argon2id key, HMAC challenge/response) followed by a real Linux login through PAM. If the user isn't logged in, KalleSync can start a GDM session for them.
- **Encryption.** ChaCha20-Poly1305 from libsodium, with per-session keys: separate keys for video, audio and telemetry, and a separate nonce stream for each telemetry direction.
- **Windows viewer.** A Win32 + Direct3D 11 window (F11 or Alt+Enter for full screen). The state of both sides is printed to the viewer's console about once a second.

## Repository layout
```
KalleSync/
├── CMakeLists.txt  CMake build for both sides (with CMakePresets.json and vcpkg.json)
├── start.sh      Linux: rebuild with CMake, install, run/restart the backend
├── linux/        Linux backend (the machine being controlled)
│   ├── kmscap/   Screen capture server (GPL-3.0, separate program; see License)
│   ├── kmscapture/ KalleSync's client for kmscap
│   └── userside/ Audio bridge that runs as the desktop user
├── windows/      Windows viewer (Win32 + Direct3D 11)
├── shared/       Code both sides build: wire protocol, UDP helpers, crypto/
└── TODO/         Known issues and planned work, one file per issue
```

## Quick start

### 1. Linux backend
Ubuntu/Debian with GDM, under Wayland or Xorg. No X11 libraries are needed. The backend and the kmscap capture server run as root.

```bash
git clone https://github.com/sarkikarl/kallesync.git
cd kallesync

# Dependencies (the second line is for building kmscap)
sudo apt install g++ pkg-config libasound2-dev libturbojpeg0-dev libpam0g-dev libpulse-dev libsodium-dev \
                 cmake libdrm-dev libgbm-dev libegl-dev libgles-dev libcap-dev

# Build, install and start the backend, then show its log
./start.sh
```

`start.sh` builds with CMake into `build/linux-release` as you, then asks for sudo and runs `linux/install.sh`. The first time, that asks for the Windows machine's IP and the password the viewer will log in with, writes them to `/etc/kallesync/`, installs the programs under `/usr/local` and sets up the systemd services. Then it starts (or restarts) `kallesync.service` and follows its log. Ctrl+C closes the log; the backend keeps running. Run `./start.sh` again after changing code.

Without CMake, `linux/compile.sh` builds the same programs:
```bash
cd linux
./compile.sh            # must be run from inside linux/
sudo ./install.sh
sudo systemctl start kallesync
```

Running `install.sh` again is safe: it keeps the existing settings and key, installs freshly built programs, and restarts the service if it is running. To change the password later, run `sudo kallesync-setup-auth`, then `sudo systemctl restart kallesync`.

**Upgrading from a version with a SHA-256 `auth.key`:** the auth key is now derived with Argon2id and the handshake carries its salt, so update the Windows viewer too: old and new versions can't log in to each other. `install.sh` (and so `./start.sh`) removes the old key and asks for the password again. It can stay the same.

Check that kmscap can see your monitors: `sudo kmscap --check`.
- **NVIDIA:** kernel modesetting must be on. `cat /sys/module/nvidia_drm/parameters/modeset` must print `Y`; if not, add `nvidia-drm.modeset=1` to the kernel command line.
- **Several monitors:** kmscap streams one monitor (its default, shown by `--check`). The mouse pointer is mapped over the whole desktop, so it only lines up when one monitor is active.

### 2. Windows viewer
Needs Visual Studio 2022 or newer with the **Desktop development with C++** workload, which includes CMake, Ninja and vcpkg. libjpeg-turbo and libsodium come from [vcpkg](https://vcpkg.io/) and are linked into the exe, so there is no DLL to copy.

1. In Visual Studio, use File → Open → Folder on the repository root (not `windows/`). Pick **Windows Release (x64)** in the configuration list and choose Build → Build All. The first configure builds libjpeg-turbo, libsodium and their dependencies through vcpkg, which takes a few minutes.
2. Run `build\windows-release\bin\Kallesync.exe`. On first run it asks for the Linux machine's IP and saves it (see [Configuration](#configuration)). Then enter the password you chose during `install.sh`, and your Linux username and password.

From the command line instead, in a **Developer PowerShell for VS**, from the repository root:
```bat
cmake --preset windows-release
cmake --build --preset windows-release
```
- **vcpkg:** the presets find it through `VCPKG_ROOT`. Visual Studio and its developer prompts set it to the vcpkg that comes with Visual Studio. Anywhere else, point `VCPKG_ROOT` at a vcpkg install.
- **VS Code:** start it from a Developer PowerShell for VS (`code .`), so CMake Tools gets the compiler and `VCPKG_ROOT` too.
- **Repository on a network share (Samba):** vcpkg's package builds can fail there with `file failed to open for writing (No such file or directory)`. Windows caches the share's folder information for a few seconds, so a folder vcpkg has just created can look missing. Configuring again often gets through. To keep vcpkg's work on a local disk, add a `CMakeUserPresets.json` next to `CMakePresets.json` (it is not committed) and build with the `windows-release-local` preset:
  ```json
  {
    "version": 3,
    "configurePresets": [{
      "name": "windows-release-local",
      "inherits": "windows-release",
      "cacheVariables": { "VCPKG_INSTALLED_DIR": "$env{LOCALAPPDATA}/KalleSync/vcpkg_installed" }
    }],
    "buildPresets": [{ "name": "windows-release-local", "configurePreset": "windows-release-local" }]
  }
  ```
  To install the vcpkg packages to C: before configuring (PowerShell, from the repository root):
  ```powershell
  & "$env:VCPKG_ROOT\vcpkg.exe" install --triplet=x64-windows-static-md "--x-install-root=$env:LOCALAPPDATA\KalleSync\vcpkg_installed"
  ```

## Configuration
Each side reads a settings file with one `key=value` per line (`#` starts a comment). Nothing needs to be changed in code.

**Linux:** `install.sh` puts everything in the standard places, so the clone isn't needed once it has run:

| File | Contents | Permissions |
|---|---|---|
| `/etc/kallesync/kallesync.conf` | Settings (template: [linux/kallesync.conf](linux/kallesync.conf)) | `0644 root:root` |
| `/etc/kallesync/auth.key` | Argon2id key, salt and cost made by `kallesync-setup-auth` (never the password) | `0600 root:root` |
| `/usr/local/bin/kallesync` | The backend, run by `kallesync.service` | `0755 root:root` |
| `/usr/local/libexec/kallesync/audio` | Audio bridge, started as the desktop user | `0750 root:kallesync` |
| `/usr/local/sbin/kallesync-setup-auth` | Sets the password (`setup_auth`) | `0755 root:root` |
| `/usr/local/bin/kmscap` | Screen capture server, run by `kmscap.service` | `0755 root:root` |
| `/etc/systemd/system/kallesync.service`, `kmscap.service` | The services | `0644 root:root` |

`kallesync` refuses to start if `auth.key` can be read by anyone but its owner, or is in the old SHA-256 format. To use another settings file, run `kallesync --config FILE`. After editing, restart: `sudo systemctl restart kallesync`.

| Key | Default | Meaning |
|---|---|---|
| `winIp` | `192.168.1.101` | Windows machine's IP (`install.sh` asks for it) |
| `handshakePortRec` | 55070 | Linux listens for the handshake here |
| `handshakePortSend` | 55071 | Linux sends its handshake replies to this port on Windows |
| `authKey` | `/etc/kallesync/auth.key` | Where the auth key is |

Older versions kept `settings.kalle` and `auth.key` in `linux/`. `install.sh` moves the settings to `/etc/kallesync/`. That key is in the old SHA-256 format, so it is removed and `install.sh` asks for the password again.

**Windows:** `%LOCALAPPDATA%\KalleSync\kallesync.conf`, the standard place for per-user settings. If it is missing, the viewer asks for the Linux IP (Enter keeps the default) and writes it. The viewer prints the path it uses at startup.
- **Portable mode:** if a `kallesync.conf` is next to `Kallesync.exe`, that file is used instead.
- **Upgrading:** older versions kept `settings.kalle` in the folder the viewer was started from. If the new file doesn't exist yet, its values are copied over once.

| Key | Default | Meaning |
|---|---|---|
| `linuxIp` | `192.168.1.69` | Linux machine's IP |
| `handshakePortRec` | 55071 | must match Linux `handshakePortSend` |
| `handshakePortSend` | 55070 | must match Linux `handshakePortRec` |

Everything else is set up at connect time:
- **Stream ports.** Windows picks free ports for the display, audio and input streams, and Linux picks one for telemetry, all from 49152–65535. They are swapped in the handshake. A firewall between the two machines must allow UDP on the two handshake ports and on 49152–65535.
- **Screen size.** Linux sends its screen size in the handshake, which is used for mouse scaling. The viewer sizes its picture from each frame, so any Linux resolution works.

Linux files from older versions may still list `kbmRecvPort`, `audioPort`, `displayPort` and `startMain`. These have no effect; `kallesync` prints a note for each, and they can be deleted.

## How it works
1. **Handshake.** Windows sends a `KALLE` hello. Linux replies with a random challenge, plus the salt and Argon2id cost stored in `auth.key`. Windows derives the password key with Argon2id (64 MiB, about 0.1 s; it refuses a cost below that) and answers with three things:
   - `HMAC-SHA256(password key, challenge)`.
   - Its Linux login, encrypted with the password key.
   - The three UDP ports it listens on.
2. **Login.** Linux checks the HMAC against `/etc/kallesync/auth.key`, then checks the credentials with PAM. It finds the user's graphical session, or starts one through GDM autologin.
3. **Session setup.**
   - Linux asks kmscap for the screen size and creates the virtual keyboard and pointer at that size.
   - It generates session keys and sends them back, encrypted with the password key, together with the screen size and its own telemetry port.
   - It starts the audio bridge as the logged-in user.
4. **Streams.** All UDP, each encrypted with its own session key.
   - **Telemetry/input loop:** Windows sends keyboard, mouse and its state about 70 times a second; Linux answers with its state.
   - **Capture thread:** frames from kmscap (`/run/kmscap/kmscap.sock`), compressed to JPEG (quality 95), encrypted and sent in 1400-byte chunks. A small unencrypted metadata packet with the frame's size and pixel format follows each frame. The thread starts when Windows' first telemetry packet asks for capture.
   - **Audio thread:** 48 kHz stereo 16-bit PCM from the bridge over `/var/lib/kallesync/audio.sock`, sent in 5 ms packets.
5. **Stopping.** `systemctl stop kallesync` (SIGTERM) or Ctrl+C (SIGINT) shuts the backend down cleanly. It stops the audio bridge, waits for the capture and audio threads, closes its sockets and removes `/var/lib/kallesync/audio.sock`. A second Ctrl+C ends it at once. If the backend dies, the kernel stops the bridge too.

## Development
- **Linux:** edit in `linux/`, then run `./start.sh` in the repository root. It rebuilds with CMake, installs the build and restarts `kallesync.service`, then follows its log. `KALLESYNC_PRESET=linux-debug ./start.sh` installs a debug build instead (`linux-asan` for ASan + UBSan). `linux/compile.sh` still builds without CMake. `linux/setup_vscode.sh` writes IntelliSense settings for VS Code.
- **CMake (both sides):** presets `linux-debug`, `linux-release`, `linux-asan` (ASan + UBSan), `windows-debug` and `windows-release`. Each builds into `build/<preset>/`.
  - `ctest --preset linux-release` runs the crypto tests in `shared/tests/` (known-answer vectors, tampering, the auth key and a handshake without the network), kmscap's tests, and the license boundary check, which makes sure no KalleSync program includes or links kmscap's GPL server code. The unit tests need GoogleTest: `sudo apt install libgtest-dev`.
  - Warnings are on: `-Wall -Wextra` / `/W4`.
- **Windows:** `Kallesync.cpp` is the Win32 + Direct3D 11 window. Everything else (handshake, settings, decoding, telemetry, input hooks, audio) is in the `kallesync_viewer_core` library, so another front end can link the same code.
- Known issues and planned work are in [TODO/](TODO/).

## License
MIT © sarkikarl: https://github.com/sarkikarl

Exception: the kmscap server in `linux/kmscap/` is a separate program under GPL-3.0 (see its [NOTICE.md](linux/kmscap/NOTICE.md)); its protocol headers and test client are MIT. KalleSync talks to it only over its Unix socket and never includes or links its code.
