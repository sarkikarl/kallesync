#!/bin/bash
# Rebuilds the Linux side with the top-level CMake project, installs it, and runs or
# restarts the kallesync service. Then it shows the backend's log.
#   ./start.sh                                 build linux-release, install, (re)start
#   KALLESYNC_PRESET=linux-debug ./start.sh    another preset (linux-debug, linux-asan)
#
# The build runs as you, so build/ never gets root-owned files. Installing needs root,
# so the script then re-runs itself with sudo. The first run asks for the Windows IP and
# the password (linux/install.sh keeps them in /etc/kallesync).
# Ctrl+C only closes the log: the backend keeps running. To stop it:
#   sudo systemctl stop kallesync

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SELF="$ROOT_DIR/$(basename "${BASH_SOURCE[0]}")"
PRESET="${KALLESYNC_PRESET:-linux-release}"
BUILD_DIR="$ROOT_DIR/build/$PRESET"

if [ $# -gt 0 ]; then
    echo "Usage: ./start.sh   (no options; KALLESYNC_PRESET=<preset> ./start.sh picks another build)"
    exit 2
fi

# ============================================================================
# 1. Build with CMake (only once: the sudo re-run below skips it)
# ============================================================================
if [ -z "$KALLESYNC_START_BUILT" ]; then
    # Started with sudo: build as the user who ran sudo, not as root.
    AS_USER=()
    if [ "$EUID" -eq 0 ] && [ -n "$SUDO_USER" ] && [ "$SUDO_USER" != root ]; then
        AS_USER=(sudo -u "$SUDO_USER" --)
    fi
    echo "[build] CMake preset $PRESET -> $BUILD_DIR"
    # CMake reads the presets from the current folder, so run it from the repository root.
    if ! CONFIGURE_LOG=$(cd "$ROOT_DIR" && "${AS_USER[@]}" cmake --preset "$PRESET" 2>&1); then
        echo "$CONFIGURE_LOG"
        echo "[error] CMake configure failed (see above)"
        exit 1
    fi
    if ! (cd "$ROOT_DIR" && "${AS_USER[@]}" cmake --build --preset "$PRESET" -j"$(nproc)"); then
        echo "[error] Build failed (see above)"
        exit 1
    fi
fi

# ============================================================================
# 2. Installing needs root. The root run gets what it needs passed explicitly:
#    sudo-rs (Ubuntu's sudo) has no -E to keep the environment.
# ============================================================================
if [ "$EUID" -ne 0 ]; then
    echo "[start] Installing needs root. Re-running with sudo..."
    exec sudo env KALLESYNC_START_BUILT=1 KALLESYNC_PRESET="$PRESET" "$SELF"
fi

# ============================================================================
# 3. Install this build. install.sh restarts kmscap.service, and kallesync.service
#    too if it is running.
# ============================================================================
SINCE="$(date '+%Y-%m-%d %H:%M:%S')"
if ! "$ROOT_DIR/linux/install.sh" --build-dir "$BUILD_DIR"; then
    echo "[error] Install failed (see above)"
    exit 1
fi

# ============================================================================
# 4. Run it if it was stopped, then follow the log from this restart on
# ============================================================================
if ! systemctl is-active --quiet kallesync.service; then
    echo "[start] Starting kallesync.service..."
    systemctl start kallesync.service
fi

echo ""
echo "[start] kallesync.service runs the $PRESET build. Its log and kmscap's follow."
echo "        Ctrl+C closes the log; the backend keeps running (sudo systemctl stop kallesync)."
exec journalctl --follow --since "$SINCE" --unit kallesync.service --unit kmscap.service
