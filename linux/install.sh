#!/bin/bash
set -e

if [ "$EUID" -ne 0 ]; then
    echo "Run as root: sudo ./install.sh"
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SERVICE_FILE="$SCRIPT_DIR/kallesync.service"
KMSCAP_SERVICE_FILE="$SCRIPT_DIR/kmscap.service"
KMSCAP_BIN="/usr/local/bin/kmscap"
GROUP_NAME="kallesync"
SHARED_DIR="/var/lib/kallesync"

# The programs come from a CMake build, which puts them all in <build folder>/bin. The
# default is the linux-release preset's folder, build/linux-release in the repository
# root (./start.sh there builds it and runs this script). Another build:
#   sudo ./install.sh --build-dir ../build/linux-debug
BUILD_DIR="$(dirname "$SCRIPT_DIR")/build/linux-release"
if [ "${1:-}" = "--build-dir" ] && [ $# -eq 2 ]; then
    BUILD_DIR="$2"
elif [ $# -gt 0 ]; then
    echo "Usage: sudo ./install.sh [--build-dir CMAKE_BUILD_FOLDER]   (default: build/linux-release)"
    exit 1
fi
if [ ! -d "$BUILD_DIR/bin" ]; then
    echo "No bin/ folder in $BUILD_DIR. Build first, in the repository root:"
    echo "  cmake --preset linux-release && cmake --build --preset linux-release"
    echo "Or run ./start.sh there: it builds, installs and starts the backend."
    exit 1
fi
BUILT="$(cd "$BUILD_DIR/bin" && pwd)"
BINARY="$BUILT/kallesync"
USERSIDE_AUDIO="$BUILT/kallesync-audio"
SETUP_AUTH="$BUILT/setup_auth"
KMSCAP_SERVER="$BUILT/kmscap"
KMSCAP_CLIENT="$BUILT/kmscap-client"
BUILD_HINT="build with CMake"

# ============================================================================
# 1. Create the kallesync group (if it doesn't exist)
# ============================================================================
if ! getent group "$GROUP_NAME" > /dev/null 2>&1; then
    groupadd "$GROUP_NAME"
    echo "[install] Created group: $GROUP_NAME"
else
    echo "[install] Group $GROUP_NAME already exists"
fi

# ============================================================================
# 2. Add the invoking user to the group
# ============================================================================
REAL_USER="${SUDO_USER:-$USER}"
if [ "$REAL_USER" != "root" ]; then
    usermod -aG "$GROUP_NAME" "$REAL_USER"
    echo "[install] Added $REAL_USER to group $GROUP_NAME"
else
    echo "[install] Warning: could not detect real user — run with: sudo ./install.sh"
fi

# ============================================================================
# 3. Create the shared directory
# ============================================================================
mkdir -p "$SHARED_DIR"
chown root:"$GROUP_NAME" "$SHARED_DIR"
chmod 0770 "$SHARED_DIR"
echo "[install] Created $SHARED_DIR (root:$GROUP_NAME 0770)"

# ============================================================================
# 4. Older versions loaded the snd-aloop module at boot. The audio bridge records the
#    default output's monitor, which needs no loopback card: on a machine with no
#    sound output, PipeWire plays into its "Dummy Output" and the monitor still carries
#    the sound. Remove the file those versions wrote (exactly one line, "snd-aloop"),
#    but not a file with anything else in it.
# ============================================================================
MODULES_CONF="/etc/modules-load.d/snd-aloop.conf"
if [ -f "$MODULES_CONF" ] && [ "$(cat "$MODULES_CONF")" = "snd-aloop" ]; then
    rm -f "$MODULES_CONF"
    echo "[install] Removed $MODULES_CONF: KalleSync no longer needs the snd-aloop module"
    if [ -d /sys/module/snd_aloop ]; then
        echo "[install] snd-aloop stays loaded until the next reboot, and its Loopback output may stay the default"
    fi
fi

# ============================================================================
# 5. Install the binaries from the build to the standard places, so
#    the service doesn't depend on this clone:
#      /usr/local/bin/kallesync              the backend
#      /usr/local/libexec/kallesync/audio    audio bridge, run as the desktop
#                                            user (group kallesync only)
#      /usr/local/sbin/kallesync-setup-auth  sets the password (setup_auth)
# ============================================================================
BIN_INSTALLED="/usr/local/bin/kallesync"
AUDIO_INSTALLED="/usr/local/libexec/kallesync/audio"
SETUP_AUTH_INSTALLED="/usr/local/sbin/kallesync-setup-auth"

# install_bin SRC DEST MODE GROUP
install_bin() {
    if [ -f "$1" ]; then
        install -D -m "$3" -o root -g "$4" "$1" "$2"
        echo "[install] Installed $2"
    elif [ -f "$2" ]; then
        echo "[install] Warning: $1 not built; keeping the existing $2. To update it, $BUILD_HINT"
    else
        echo "[install] Warning: $1 not found — $BUILD_HINT first"
    fi
}
install_bin "$BINARY"         "$BIN_INSTALLED"        0755 root
install_bin "$USERSIDE_AUDIO" "$AUDIO_INSTALLED"      0750 "$GROUP_NAME"
install_bin "$SETUP_AUTH"     "$SETUP_AUTH_INSTALLED" 0755 root

# ============================================================================
# 6. Install kmscap, the screen capture server, from the build.
#    It runs as root through kmscap.service, so it needs no setcap.
# ============================================================================
if [ -x "$KMSCAP_SERVER" ]; then
    install -m 0755 "$KMSCAP_SERVER" "$KMSCAP_BIN"
    if [ -x "$KMSCAP_CLIENT" ]; then
        install -m 0755 "$KMSCAP_CLIENT" /usr/local/bin/kmscap-client
    fi
    echo "[install] Installed kmscap to $KMSCAP_BIN"
elif [ -x "$KMSCAP_BIN" ]; then
    echo "[install] kmscap not built here; using the existing $KMSCAP_BIN"
else
    echo "[install] Warning: kmscap not found — $BUILD_HINT first. Screen capture will not work."
fi

# ============================================================================
# 7. Settings and auth key in /etc/kallesync (standard location for a system
#    service). Existing files are kept. Files from older versions, which kept
#    them in this folder, are moved there. Anything still missing is set up
#    here: the Windows IP is asked for and setup_auth asks for the password.
# ============================================================================
CONF_DIR="/etc/kallesync"
CONF_FILE="$CONF_DIR/kallesync.conf"
KEY_FILE="$CONF_DIR/auth.key"
CONF_TEMPLATE="$SCRIPT_DIR/kallesync.conf"
OLD_SETTINGS="$SCRIPT_DIR/settings.kalle"
OLD_KEY="$SCRIPT_DIR/auth.key"

valid_ipv4() {
    [[ "$1" =~ ^[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}$ ]] || return 1
    local IFS=. n
    for n in $1; do (( 10#$n <= 255 )) || return 1; done
}

install -d -m 0755 -o root -g root "$CONF_DIR"

# --- Settings ---
if [ -f "$CONF_FILE" ]; then
    echo "[install] Keeping existing $CONF_FILE"
elif [ -f "$OLD_SETTINGS" ]; then
    install -m 0644 -o root -g root "$OLD_SETTINGS" "$CONF_FILE"
    rm -f "$OLD_SETTINGS"
    echo "[install] Moved $OLD_SETTINGS to $CONF_FILE"
else
    DEFAULT_WIN_IP=$(sed -n 's/^winIp=//p' "$CONF_TEMPLATE")
    WIN_IP="$DEFAULT_WIN_IP"
    if [ -t 0 ]; then
        while true; do
            read -r -p "Windows machine's IP address [$DEFAULT_WIN_IP]: " WIN_IP
            WIN_IP="${WIN_IP:-$DEFAULT_WIN_IP}"
            valid_ipv4 "$WIN_IP" && break
            echo "  '$WIN_IP' is not an IPv4 address (example: $DEFAULT_WIN_IP)"
        done
    else
        echo "[install] No terminal to ask on: using winIp=$WIN_IP, edit $CONF_FILE to change it"
    fi
    sed "s/^winIp=.*/winIp=$WIN_IP/" "$CONF_TEMPLATE" > "$CONF_FILE"
    chown root:root "$CONF_FILE"
    chmod 0644 "$CONF_FILE"
    echo "[install] Created $CONF_FILE (winIp=$WIN_IP)"
fi

# --- Auth key (root only) ---
# Keys from before the switch to Argon2id are 32 bytes: SHA256(password), unsalted.
# kallesync refuses them, so they are removed and a new key is made below. The
# password can stay the same.
for OLD_FORMAT in "$KEY_FILE" "$OLD_KEY"; do
    if [ -f "$OLD_FORMAT" ] && [ "$(stat -c %s "$OLD_FORMAT")" -eq 32 ]; then
        rm -f "$OLD_FORMAT"
        echo "[install] Removed $OLD_FORMAT: old unsalted SHA-256 key, which kallesync no longer accepts"
    fi
done
if [ -f "$KEY_FILE" ]; then
    chown root:root "$KEY_FILE"
    chmod 0600 "$KEY_FILE"
    echo "[install] Keeping existing $KEY_FILE (root only, 0600)"
elif [ -f "$OLD_KEY" ]; then
    install -m 0600 -o root -g root "$OLD_KEY" "$KEY_FILE"
    rm -f "$OLD_KEY"
    echo "[install] Moved $OLD_KEY to $KEY_FILE (root only, 0600)"
elif [ -x "$SETUP_AUTH_INSTALLED" ] && [ -t 0 ]; then
    echo "[install] No auth key yet. Choose the password the Windows viewer will log in with."
    for attempt in 1 2 3; do
        "$SETUP_AUTH_INSTALLED" "$KEY_FILE" && break
    done
    if [ ! -f "$KEY_FILE" ]; then
        echo "[install] Warning: no auth key created. Run later: sudo kallesync-setup-auth"
    fi
elif [ -x "$SETUP_AUTH_INSTALLED" ]; then
    echo "[install] Warning: no auth key, and no terminal to ask for the password. Run: sudo kallesync-setup-auth"
else
    echo "[install] Warning: no auth key and setup_auth isn't built ($BUILD_HINT, then run this script again)"
fi

# ============================================================================
# 8. Install and enable the systemd services
# ============================================================================
install -m 0644 "$SERVICE_FILE" /etc/systemd/system/kallesync.service
install -m 0644 "$KMSCAP_SERVICE_FILE" /etc/systemd/system/kmscap.service
systemctl daemon-reload

systemctl enable kallesync.service
echo "[install] Installed and enabled kallesync.service (runs $BIN_INSTALLED)"

if [ -x "$KMSCAP_BIN" ]; then
    systemctl enable kmscap.service
    systemctl restart kmscap.service   # (re)start with the binary just installed
    echo "[install] Installed, enabled and started kmscap.service"
else
    echo "[install] Installed kmscap.service, but did not enable it: $KMSCAP_BIN is missing"
fi

# Pick up the binaries just installed if the backend is already running
if systemctl is-active --quiet kallesync.service; then
    systemctl restart kallesync.service
    echo "[install] Restarted kallesync.service with the new binaries"
fi

echo ""
echo "=== Install complete ==="
echo ""
echo "  Backend service:  sudo systemctl start kallesync   (starts kmscap.service too)"
echo "  Settings:         $CONF_FILE   (restart the service after editing)"
echo "  Change password:  sudo kallesync-setup-auth"
echo "  After changing code: ./start.sh in the repository root rebuilds, installs and restarts"
echo "  Check capture:    sudo kmscap-client --socket /run/kmscap/kmscap.sock --list"
echo ""
echo "  NOTE: Log out and back in for group membership to take effect,"
echo "        or run: newgrp $GROUP_NAME"
