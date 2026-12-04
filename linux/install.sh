#!/bin/bash
set -e

if [ "$EUID" -ne 0 ]; then
    echo "Run as root: sudo ./install.sh"
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SERVICE_FILE="$SCRIPT_DIR/kallesync.service"
KMSCAP_SERVICE_FILE="$SCRIPT_DIR/kmscap.service"
BINARY="$SCRIPT_DIR/kallesync"
USERSIDE_AUDIO="$SCRIPT_DIR/userside/audio"
KMSCAP_BUILD="$SCRIPT_DIR/kmscap/build"
KMSCAP_BIN="/usr/local/bin/kmscap"
GROUP_NAME="kallesync"
SHARED_DIR="/var/lib/kallesync"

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
# 4. Ensure snd-aloop loads on boot
# ============================================================================
MODULES_CONF="/etc/modules-load.d/snd-aloop.conf"
if [ ! -f "$MODULES_CONF" ]; then
    echo "snd-aloop" > "$MODULES_CONF"
    echo "[install] Persisted snd-aloop module"
fi

# ============================================================================
# 5. Check binaries exist
# ============================================================================
if [ ! -f "$BINARY" ]; then
    echo "[install] Warning: $BINARY not found — run ./compile.sh first"
fi
if [ ! -f "$USERSIDE_AUDIO" ]; then
    echo "[install] Warning: $USERSIDE_AUDIO not found — run ./compile.sh first"
fi

# Set group on the userside audio binary so it can access the socket
if [ -f "$USERSIDE_AUDIO" ]; then
    chgrp "$GROUP_NAME" "$USERSIDE_AUDIO"
    chmod 0750 "$USERSIDE_AUDIO"
    echo "[install] Set $USERSIDE_AUDIO to group $GROUP_NAME"
fi

# ============================================================================
# 6. Install kmscap, the screen capture server (built by ./compile.sh).
#    It runs as root through kmscap.service, so it needs no setcap.
# ============================================================================
if [ -x "$KMSCAP_BUILD/kmscap" ]; then
    install -m 0755 "$KMSCAP_BUILD/kmscap" "$KMSCAP_BIN"
    if [ -x "$KMSCAP_BUILD/client/kmscap-client" ]; then
        install -m 0755 "$KMSCAP_BUILD/client/kmscap-client" /usr/local/bin/kmscap-client
    fi
    echo "[install] Installed kmscap to $KMSCAP_BIN"
elif [ -x "$KMSCAP_BIN" ]; then
    echo "[install] kmscap not built here; using the existing $KMSCAP_BIN"
else
    echo "[install] Warning: kmscap not found — run ./compile.sh first. Screen capture will not work."
fi

# ============================================================================
# 7. Install and enable the systemd services
# ============================================================================
# kallesync.service: fill in this folder's path (the binary and auth.key live here)
INSTALL_DIR_ESCAPED=$(printf '%s' "$SCRIPT_DIR" | sed 's/[&|\\]/\\&/g')
sed "s|@INSTALL_DIR@|$INSTALL_DIR_ESCAPED|g" "$SERVICE_FILE" > /etc/systemd/system/kallesync.service
cp "$KMSCAP_SERVICE_FILE" /etc/systemd/system/kmscap.service
systemctl daemon-reload

systemctl enable kallesync.service
echo "[install] Installed and enabled kallesync.service (runs $BINARY)"

if [ -x "$KMSCAP_BIN" ]; then
    systemctl enable kmscap.service
    systemctl restart kmscap.service   # (re)start with the binary just installed
    echo "[install] Installed, enabled and started kmscap.service"
else
    echo "[install] Installed kmscap.service, but did not enable it: $KMSCAP_BIN is missing"
fi

echo ""
echo "=== Install complete ==="
echo ""
echo "  Backend service: sudo systemctl start kallesync   (starts kmscap.service too)"
echo "  Frontend/audio:  $SCRIPT_DIR/userside/audio"
echo "  Check capture:   sudo kmscap-client --socket /run/kmscap/kmscap.sock --list"
echo ""
echo "  NOTE: Log out and back in for group membership to take effect,"
echo "        or run: newgrp $GROUP_NAME"
