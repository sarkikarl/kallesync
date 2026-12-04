





































































































#!/bin/bash
set -e

if [ "$EUID" -ne 0 ]; then
    echo "Run as root: sudo ./install.sh"
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SERVICE_FILE="$SCRIPT_DIR/kallesync.service"
BINARY="$SCRIPT_DIR/kallesync"
USERSIDE_AUDIO="$SCRIPT_DIR/userside/audio"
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
# 6. Install and enable the systemd service
# ============================================================================
cp "$SERVICE_FILE" /etc/systemd/system/kallesync.service
systemctl daemon-reload
systemctl enable kallesync.service
echo "[install] Installed and enabled kallesync.service"

echo ""
echo "=== Install complete ==="
echo ""
echo "  Backend service: sudo systemctl start kallesync"
echo "  Frontend/audio:  $SCRIPT_DIR/userside/audio"
echo ""
echo "  NOTE: Log out and back in for group membership to take effect,"
echo "        or run: newgrp $GROUP_NAME"
