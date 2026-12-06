#!/bin/bash

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BINARY="$SCRIPT_DIR/kallesync"
MODULES_CONF="/etc/modules-load.d/snd-aloop.conf"

# ============================================================================
# Must run as root (kmscap, /dev/uinput, PAM); -E keeps the user environment
# ============================================================================
if [ "$EUID" -ne 0 ]; then
    echo "KalleSync requires root. Re-running with sudo -E..."
    exec sudo -E "$0" "$@"
fi

# ============================================================================
# ALSA loopback module
# ============================================================================
if ! lsmod | grep -q "^snd_aloop"; then
    echo "[setup] Loading snd-aloop kernel module..."
    modprobe snd-aloop
fi

if [ ! -f "$MODULES_CONF" ]; then
    echo "[setup] Persisting snd-aloop across reboots..."
    echo "snd-aloop" > "$MODULES_CONF"
fi

# ============================================================================
# kmscap screen capture server: runs as root, KalleSync connects to
# /run/kmscap/kmscap.sock. Use kmscap.service if install.sh set it up,
# otherwise start kmscap here and stop it again on exit.
# ============================================================================
KMSCAP_BIN="/usr/local/bin/kmscap"
KMSCAP_SOCK="/run/kmscap/kmscap.sock"
KMSCAP_PID=""
if systemctl cat kmscap.service > /dev/null 2>&1; then
    systemctl start kmscap.service   # does nothing if it is already running
elif [ -S "$KMSCAP_SOCK" ] && pgrep -u root -x kmscap > /dev/null; then
    echo "[setup] kmscap already running"
elif [ -x "$KMSCAP_BIN" ]; then
    echo "[setup] Starting kmscap..."
    "$KMSCAP_BIN" --socket "$KMSCAP_SOCK" &
    KMSCAP_PID=$!
else
    echo "[warn] kmscap not found at $KMSCAP_BIN — screen capture will not work."
    echo "       Run ./compile.sh, then sudo ./install.sh"
fi

# ============================================================================
# Launch backend
# ============================================================================
cleanup() {
    echo "[stop] Shutting down..."
    if [ -n "$KMSCAP_PID" ]; then
        kill "$KMSCAP_PID" 2>/dev/null
    fi
    exit 0
}
trap cleanup INT TERM

# kallesync reads its settings and auth key from /etc/kallesync (set up by install.sh)
if [ ! -f "$BINARY" ]; then
    echo "[error] Binary not found: $BINARY"
    echo "        Run ./compile.sh first"
    exit 1
fi

echo "[start] Launching KalleSync backend..."
"$BINARY" "$@"

cleanup
