# KalleSync

Remote desktop for your own LAN: a Linux machine streams its screen and audio to a Windows viewer, and the Windows side sends keyboard and mouse input back. Everything after login is encrypted.

> **Status:** work in progress. It works on the author's setup. Network addresses are still hard-coded (see [TODO/](TODO/)).

## Features
- **Screen streaming.** KMS/DRM capture through the bundled [kmscap](linux/kmscap/) server (cursor included, works under Wayland and Xorg), JPEG compression with libjpeg-turbo, UDP transport.
- **Audio streaming.** PulseAudio capture through a small helper that runs as the logged-in user, bridged to the root backend over a Unix socket.
- **Input.** Keyboard and mouse from Windows are injected on Linux through two virtual `uinput` devices: a keyboard and an absolute pointer.
- **Authentication.** A shared password (HMAC challenge/response) followed by a real Linux login through PAM. If the user isn't logged in, KalleSync can start a GDM session for them.
- **Encryption.** ChaCha20-Poly1305 with per-session keys and a separate nonce stream for each direction.
- **Windows viewer.** A Win32 + Direct3D 11 viewport with telemetry overlay.

## Repository layout
```
KalleSync/
├── linux/        Linux backend (the machine being controlled)
│   ├── kmscap/   Screen capture server (GPL-3.0, separate program; see License)
│   ├── kmscapture/ KalleSync's client for kmscap
│   ├── userside/ Audio bridge that runs as the desktop user
│   ├── crypto/   Copy of crypto/ so linux/ builds on its own (temporary)
│   └── notes/    Scratch notes and debug dumps
├── windows/      Windows viewer (Visual Studio project)
├── crypto/       Header-only crypto + handshake, used by both sides
├── shared/       Future home of code shared by both sides (empty for now)
├── archive/      Old experiments kept for reference, not built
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

# Build kallesync, the audio bridge and kmscap (must be run from inside linux/)
./compile.sh

# Create auth.key from the shared password (run once)
g++ -std=c++17 -O2 -o setup_auth crypto/setup_auth.cpp
./setup_auth

# Install kmscap and the systemd services (kmscap.service starts right away)
sudo ./install.sh
sudo systemctl start kallesync
# ...or run the backend in the foreground instead (starts kmscap if needed)
./start.sh
```

Check that kmscap can see your monitors: `sudo kmscap --check`.
- **NVIDIA:** kernel modesetting must be on. `cat /sys/module/nvidia_drm/parameters/modeset` must print `Y`; if not, add `nvidia-drm.modeset=1` to the kernel command line.
- **Several monitors:** kmscap streams one monitor (its default, shown by `--check`). The mouse pointer is mapped over the whole desktop, so it only lines up when one monitor is active.

### 2. Windows viewer
1. Install [libjpeg-turbo](https://libjpeg-turbo.org/) (64-bit) to `C:\libjpeg-turbo64`.
2. Open `windows/Kallesync.vcxproj` in Visual Studio 2022.
3. Build **Release | x64** and run it. On first run it asks for the Linux machine's IP and saves it to `settings.kalle`. Then enter the same password you gave `setup_auth`, and your Linux username and password.

## Configuration
Each side reads a `settings.kalle` file with one `key=value` per line (`#` starts a comment). Nothing needs to be changed in code.

**Linux:** `linux/settings.kalle`. The first run of `kallesync` (service or `start.sh`) creates it with the defaults. Set `winIp` to the Windows machine's address, then restart (`sudo systemctl restart kallesync`).

| Key | Default | Meaning |
|---|---|---|
| `winIp` | `192.168.1.101` | Windows machine's IP |
| `handshakePortRec` | 55070 | Linux listens for the handshake here |
| `handshakePortSend` | 55071 | Linux sends its handshake replies to this port on Windows |

**Windows:** `settings.kalle` in the folder the viewer is started from. When running from Visual Studio, that is the `windows/` project folder. If the file is missing, the viewer asks for the Linux IP (Enter keeps the default) and writes it.

| Key | Default | Meaning |
|---|---|---|
| `linuxIp` | `192.168.1.69` | Linux machine's IP |
| `handshakePortRec` | 55071 | must match Linux `handshakePortSend` |
| `handshakePortSend` | 55070 | must match Linux `handshakePortRec` |

Everything else is set up at connect time:
- **Stream ports.** Windows picks free ports for the display, audio and input streams, and Linux picks one for telemetry, all from 49152–65535. They are swapped in the handshake. A firewall between the two machines must allow UDP on the two handshake ports and on 49152–65535.
- **Screen size.** Linux sends its screen size in the handshake, which is used for mouse scaling. The viewer sizes its picture from each frame, so any Linux resolution works.

The Linux file also lists `kbmRecvPort`, `audioPort`, `displayPort` and `startMain`. The handshake replaces the three ports, and `startMain` is not used yet, so changing them has no effect. Leftovers are tracked in [TODO/001](TODO/001-hardcoded-ip-addresses.md).

## How it works
1. **Handshake.** Windows sends `KALLE` hello. Linux replies with a random challenge. Windows answers with `HMAC-SHA256(SHA256(password), challenge)` and its Linux login, encrypted.
2. **Login.** Linux checks the HMAC against `auth.key`, then checks the credentials with PAM. It finds the user's graphical session, or starts one through GDM autologin.
3. **Session keys.** Linux generates session keys and sends them back. All later traffic is encrypted with ChaCha20-Poly1305.
4. **Streams.**
   - Telemetry/KBM loop: state and input in both directions.
   - Capture thread: screen frames from kmscap (`/run/kmscap/kmscap.sock`) to Windows.
   - Audio thread: PCM from the userside bridge over a Unix socket, then UDP to Windows.

## Development
- Linux: edit in `linux/` and rebuild with `./compile.sh`. `setup_vscode.sh` writes IntelliSense settings for VS Code.
- Windows: Visual Studio project in `windows/`.
- Known issues and planned work are in [TODO/](TODO/).

## License
MIT © sarkikarl: https://github.com/sarkikarl

Exception: the kmscap server in `linux/kmscap/` is a separate program under GPL-3.0 (see its [NOTICE.md](linux/kmscap/NOTICE.md)); its protocol headers and test client are MIT. KalleSync talks to it only over its Unix socket and never includes or links its code.
