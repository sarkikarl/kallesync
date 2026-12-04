# KalleSync

Remote desktop for your own LAN: a Linux machine streams its screen and audio to a Windows viewer, and the Windows side sends keyboard and mouse input back. Everything after login is encrypted.

> **Status:** work in progress. It works on the author's setup. Network addresses are still hard-coded (see [TODO/](TODO/)).

## Features
- **Screen streaming.** X11 capture (XShm + XFixes cursor), JPEG compression with libjpeg-turbo, UDP transport.
- **Audio streaming.** PulseAudio capture through a small helper that runs as the logged-in user, bridged to the root backend over a Unix socket.
- **Input.** Keyboard and mouse from Windows are injected on Linux through a virtual `uinput` device.
- **Authentication.** A shared password (HMAC challenge/response) followed by a real Linux login through PAM. If the user isn't logged in, KalleSync can start a GDM session for them.
- **Encryption.** ChaCha20-Poly1305 with per-session keys and a separate nonce stream for each direction.
- **Windows viewer.** A Win32 + Direct3D 11 viewport with telemetry overlay.

## Repository layout
```
KalleSync/
├── linux/        Linux backend (the machine being controlled)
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
Tested on Ubuntu/Debian with GDM and X11 or XWayland.

```bash
git clone https://github.com/sarkikarl/kallesync.git
cd kallesync/linux

# Dependencies
sudo apt install g++ pkg-config libx11-dev libxext-dev libxfixes-dev \
                 libasound2-dev libturbojpeg0-dev libpam0g-dev libpulse-dev

# Build (must be run from inside linux/)
./compile.sh

# Create auth.key from the shared password (run once)
g++ -std=c++17 -O2 -o setup_auth crypto/setup_auth.cpp
./setup_auth

# Run in the foreground...
./start.sh
# ...or install as a systemd service (edit the paths in kallesync.service first)
sudo ./install.sh
sudo systemctl start kallesync
```

### 2. Windows viewer
1. Install [libjpeg-turbo](https://libjpeg-turbo.org/) (64-bit) to `C:\libjpeg-turbo64`.
2. Open `windows/Kallesync.vcxproj` in Visual Studio 2022.
3. Build **Release | x64** and run it. Enter the same password you gave `setup_auth`, then your Linux username and password.

## Configuration
The addresses and ports are currently set in code:

| Setting | Where | Default |
|---|---|---|
| Windows IP (Linux side) | `linux/config.cpp` | `192.168.1.101` |
| Linux IP (Windows side) | `windows/config.cpp` | `192.168.1.69` |
| Handshake ports | `linux/config.cpp` | 55070 (recv) / 55071 (send) |
| Telemetry / KBM ports | `linux/config.cpp` | 55079 / 55080 |
| Audio port | `linux/config.cpp` | 55069 |
| Display port | `linux/config.cpp` | 55059 |

Change these to match your network before you build. Moving them to a config file is tracked in [TODO/001](TODO/001-hardcoded-ip-addresses.md).

## How it works
1. **Handshake.** Windows sends `KALLE` hello. Linux replies with a random challenge. Windows answers with `HMAC-SHA256(SHA256(password), challenge)` and its Linux login, encrypted.
2. **Login.** Linux checks the HMAC against `auth.key`, then checks the credentials with PAM. It finds the user's graphical session, or starts one through GDM autologin.
3. **Session keys.** Linux generates session keys and sends them back. All later traffic is encrypted with ChaCha20-Poly1305.
4. **Streams.**
   - Telemetry/KBM loop: state and input in both directions.
   - Capture thread: screen frames from Linux to Windows.
   - Audio thread: PCM from the userside bridge over a Unix socket, then UDP to Windows.

## Development
- Linux: edit in `linux/` and rebuild with `./compile.sh`. `setup_vscode.sh` writes IntelliSense settings for VS Code.
- Windows: Visual Studio project in `windows/`.
- Known issues and planned work are in [TODO/](TODO/).

## License
MIT © sarkikarl: https://github.com/sarkikarl
