#!/bin/bash

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BINARY="$SCRIPT_DIR/kallesync"
MODULES_CONF="/etc/modules-load.d/snd-aloop.conf"

# ============================================================================
# Must run as root with -E to preserve user environment for audio bridge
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
# Launch backend
# ============================================================================
cleanup() {
    echo "[stop] Shutting down..."
    exit 0
}
trap cleanup INT TERM

if [ ! -f "$BINARY" ]; then
    echo "[error] Binary not found: $BINARY"
    echo "        Run ./compile.sh first"
    exit 1
fi

echo "[start] Launching KalleSync backend..."
"$BINARY"

cleanup
