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
# 7. Settings and auth key in /etc/kallesync (standard location for a system
#    service). Existing files are kept. Files from older versions, which kept
#    them in this folder, are moved there. Anything still missing is set up
#    here: the Windows IP is asked for and setup_auth asks for the password.
# ============================================================================
CONF_DIR="/etc/kallesync"
CONF_FILE="$CONF_DIR/kallesync.conf"
KEY_FILE="$CONF_DIR/auth.key"
CONF_TEMPLATE="$SCRIPT_DIR/kallesync.conf"
SETUP_AUTH="$SCRIPT_DIR/setup_auth"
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
if [ -f "$KEY_FILE" ]; then
    chown root:root "$KEY_FILE"
    chmod 0600 "$KEY_FILE"
    echo "[install] Keeping existing $KEY_FILE (root only, 0600)"
elif [ -f "$OLD_KEY" ]; then
    install -m 0600 -o root -g root "$OLD_KEY" "$KEY_FILE"
    rm -f "$OLD_KEY"
    echo "[install] Moved $OLD_KEY to $KEY_FILE (root only, 0600)"
elif [ -x "$SETUP_AUTH" ] && [ -t 0 ]; then
    echo "[install] No auth key yet. Choose the password the Windows viewer will log in with."
    for attempt in 1 2 3; do
        "$SETUP_AUTH" "$KEY_FILE" && break
    done
    if [ ! -f "$KEY_FILE" ]; then
        echo "[install] Warning: no auth key created. Run later: sudo $SETUP_AUTH"
    fi
elif [ -x "$SETUP_AUTH" ]; then
    echo "[install] Warning: no auth key, and no terminal to ask for the password. Run: sudo $SETUP_AUTH"
else
    echo "[install] Warning: no auth key and setup_auth isn't built. Run ./compile.sh, then: sudo $SETUP_AUTH"
fi

# ============================================================================
# 8. Install and enable the systemd services
# ============================================================================
# kallesync.service: fill in this folder's path (the binary lives here)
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
echo "  Settings:        $CONF_FILE   (restart the service after editing)"
echo "  Change password: sudo $SETUP_AUTH"
echo "  Frontend/audio:  $SCRIPT_DIR/userside/audio"
echo "  Check capture:   sudo kmscap-client --socket /run/kmscap/kmscap.sock --list"
echo ""
echo "  NOTE: Log out and back in for group membership to take effect,"
echo "        or run: newgrp $GROUP_NAME"
