# KalleSync

Remote desktop for your own LAN: a Linux machine streams its screen and audio to a Windows viewer, and the Windows side sends keyboard and mouse input back. All traffic after login is encrypted, except a small header on each video frame that carries its size.

> **Status:** work in progress. It works on the author's setup. Known issues and planned work are in [TODO/](TODO/).

## Features
- **Screen streaming.** KMS/DRM capture through the bundled [kmscap](linux/kmscap/) server (cursor included, works under Wayland and Xorg), JPEG compression with libjpeg-turbo, UDP transport. The viewer follows resolution changes.
- **Audio streaming.** Whatever is playing on Linux, taken from the default output's monitor through PulseAudio (or PipeWire's PulseAudio server). A small bridge runs as the logged-in user and hands the sound to the root backend over a Unix socket. Windows plays it through WASAPI.
- **Input.** Windows captures the keyboard and mouse with low-level hooks and sends Linux key codes. Linux injects them through two virtual `uinput` devices: a keyboard and an absolute pointer.
- **Authentication.** A shared password (HMAC challenge/response) followed by a real Linux login through PAM. If the user isn't logged in, KalleSync can start a GDM session for them.
- **Encryption.** ChaCha20-Poly1305 with per-session keys: separate keys for video, audio and telemetry, and a separate nonce stream for each telemetry direction.
- **Windows viewer.** A Win32 + Direct3D 11 window (F11 or Alt+Enter for full screen). The state of both sides is printed to the viewer's console about once a second.

## Repository layout
```
KalleSync/
├── linux/        Linux backend (the machine being controlled)
│   ├── kmscap/   Screen capture server (GPL-3.0, separate program; see License)
│   ├── kmscapture/ KalleSync's client for kmscap
│   ├── userside/ Audio bridge that runs as the desktop user
│   └── crypto/   Copy of crypto/ so linux/ builds on its own (temporary)
├── windows/      Windows viewer (Visual Studio project)
├── crypto/       Header-only crypto + handshake, used by both sides
├── shared/       Future home of code shared by both sides (empty for now)
└── TODO/         Known issues and planned work, one file per issue
```

## Quick start

### 1. Linux backend
Ubuntu/Debian with GDM, under Wayland or Xorg. No X11 libraries are needed. The backend and the kmscap capture server run as root.

```bash
git clone https://github.com/sarkikarl/kallesync.git
cd kallesync/linux

# Dependencies (the second line is for building kmscap)
sudo apt install g++ pkg-config libasound2-dev libturbojpeg0-dev libpam0g-dev libpulse-dev \
                 cmake libdrm-dev libgbm-dev libegl-dev libgles-dev libcap-dev

# Build kallesync, the audio bridge, setup_auth and kmscap (must be run from inside linux/)
./compile.sh

# Install. Asks for the Windows machine's IP and the password the viewer will log in
# with, writes them to /etc/kallesync/, installs the programs under /usr/local and sets
# up the systemd services (kmscap.service starts right away)
sudo ./install.sh
sudo systemctl start kallesync
# ...or run the backend from this folder in the foreground instead (starts kmscap if needed)
./start.sh
```

Running `install.sh` again is safe: it keeps the existing settings and key, installs freshly built programs, and restarts the service if it is running. To change the password later, run `sudo kallesync-setup-auth`, then `sudo systemctl restart kallesync`.

Check that kmscap can see your monitors: `sudo kmscap --check`.
- **NVIDIA:** kernel modesetting must be on. `cat /sys/module/nvidia_drm/parameters/modeset` must print `Y`; if not, add `nvidia-drm.modeset=1` to the kernel command line.
- **Several monitors:** kmscap streams one monitor (its default, shown by `--check`). The mouse pointer is mapped over the whole desktop, so it only lines up when one monitor is active.

### 2. Windows viewer
1. Install [libjpeg-turbo](https://libjpeg-turbo.org/) (64-bit Visual C++ build) to its default folder, `C:\libjpeg-turbo64`.
   - The project only sets the include folder (`C:\libjpeg-turbo64\include`). If the linker can't find `turbojpeg.lib`, add `C:\libjpeg-turbo64\lib` under Linker → General → Additional Library Directories.
   - At run time `turbojpeg.dll` (in `C:\libjpeg-turbo64\bin`) must be on `PATH` or next to `Kallesync.exe`.
2. Open `windows/Kallesync.slnx` in Visual Studio 2026 (the project uses platform toolset v145). Visual Studio 2022 can build it after retargeting to v143 (Project → Retarget Solution).
3. Build **Release | x64**; the Win32 configurations aren't set up. Run it. On first run it asks for the Linux machine's IP and saves it (see [Configuration](#configuration)). Then enter the password you chose during `install.sh`, and your Linux username and password.

## Configuration
Each side reads a settings file with one `key=value` per line (`#` starts a comment). Nothing needs to be changed in code.

**Linux:** `install.sh` puts everything in the standard places, so the clone isn't needed once it has run:

| File | Contents | Permissions |
|---|---|---|
| `/etc/kallesync/kallesync.conf` | Settings (template: [linux/kallesync.conf](linux/kallesync.conf)) | `0644 root:root` |
| `/etc/kallesync/auth.key` | `SHA256(password)` made by `kallesync-setup-auth` | `0600 root:root` |
| `/usr/local/bin/kallesync` | The backend, run by `kallesync.service` | `0755 root:root` |
| `/usr/local/libexec/kallesync/audio` | Audio bridge, started as the desktop user | `0750 root:kallesync` |
| `/usr/local/sbin/kallesync-setup-auth` | Sets the password (`setup_auth`) | `0755 root:root` |
| `/usr/local/bin/kmscap` | Screen capture server, run by `kmscap.service` | `0755 root:root` |
| `/etc/systemd/system/kallesync.service`, `kmscap.service` | The services | `0644 root:root` |

`kallesync` refuses to start if `auth.key` can be read by anyone but its owner. To use another settings file, run `kallesync --config FILE` (`./start.sh --config FILE` passes it through). After editing, restart: `sudo systemctl restart kallesync`.

| Key | Default | Meaning |
|---|---|---|
| `winIp` | `192.168.1.101` | Windows machine's IP (`install.sh` asks for it) |
| `handshakePortRec` | 55070 | Linux listens for the handshake here |
| `handshakePortSend` | 55071 | Linux sends its handshake replies to this port on Windows |
| `authKey` | `/etc/kallesync/auth.key` | Where the auth key is |

Older versions kept `settings.kalle` and `auth.key` in `linux/`. `install.sh` moves them to `/etc/kallesync/`.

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
1. **Handshake.** Windows sends a `KALLE` hello. Linux replies with a random challenge. Windows answers with three things:
   - `HMAC-SHA256(SHA256(password), challenge)`.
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

## Development
- Linux: edit in `linux/` and rebuild with `./compile.sh`. `./start.sh` runs that build directly. The service runs the installed copy, so run `sudo ./install.sh` to update it. `setup_vscode.sh` writes IntelliSense settings for VS Code.
- Windows: Visual Studio solution `windows/Kallesync.slnx`.
- Known issues and planned work are in [TODO/](TODO/).

## License
MIT © sarkikarl: https://github.com/sarkikarl

Exception: the kmscap server in `linux/kmscap/` is a separate program under GPL-3.0 (see its [NOTICE.md](linux/kmscap/NOTICE.md)); its protocol headers and test client are MIT. KalleSync talks to it only over its Unix socket and never includes or links its code.
