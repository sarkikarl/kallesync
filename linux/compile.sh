#!/bin/bash

# Build script for the KalleSync Linux backend. Run it from inside linux/.
# Builds kallesync, the userside audio bridge, and kmscap (the screen capture server).

# Libraries needed
LIBS="-lasound -lpthread -lturbojpeg -lpam -lsodium"

# kmscap capture talks to the kmscap server over its socket and needs only kmscap's MIT
# protocol headers. Never add kmscap/src (the GPL server) to the include path.
# ../shared holds the code both sides build: protocol.h and the UDP client/server.
CFLAGS="-Ikmscap/protocol -I../shared"

# Source files to compile (excluding headers)    chmod +x compile.sh
SOURCE_FILES=(
    "main.cpp"
    "config.cpp"
    "threadStructures.cpp"              # Main application with pure binary networking
    "capture.cpp"           #ScreenCapture.cpp    # Pure binary screen capture         # Settings management (unchanged)
    "SetSettings.cpp"       # System info gathering (unchanged)
    "frameComp.cpp"
    "udp.cpp"
    "../shared/udpServer.cpp"
    "Controls.cpp"
    "kbm.cpp"
    "memoryServer.cpp"
    "../shared/udpClient.cpp"
    "audio.cpp"
    "session.cpp"
    "launcher.cpp"
    "handshake.cpp"         # logs the Windows viewer in
    "kmscapture/kmscapture.cpp" # screen capture through the kmscap server
)

# Optional files (if you want to keep UI support)
# "TrayApp.cpp"           # GUI tray application (optional)

# Create object files list
OBJECT_FILES=()

echo "=== KalleSync Pure Binary Compilation ==="
echo "Compiling with pure binary networking support..."

# Compile each source file
echo "Compiling source files..."
for src in "${SOURCE_FILES[@]}"; do
    if [ -f "$src" ]; then
        # Objects go next to the source, except shared/ ones, which land here in linux/
        # so the build never writes into shared/.
        obj="${src%.cpp}.o"
        obj="${obj#../shared/}"
        echo "  $src -> $obj"
        g++ -c "$src" $CFLAGS -std=c++17 -O2 -o "$obj"
        if [ $? -ne 0 ]; then
            echo "Error compiling $src"
            exit 1
        fi
        OBJECT_FILES+=("$obj")
    else
        echo "Error: source file $src not found"
        exit 1
    fi
done

# Link the application
echo "Linking KalleSync application..."
g++ "${OBJECT_FILES[@]}" $LIBS -o kallesync

if [ $? -eq 0 ]; then
    echo "=== Compilation Successful ==="
    echo "Binary executable: ./kallesync"
    echo ""
    echo "Features enabled:"
    echo "  ✓ Pure binary networking (no string truncation)"
    echo "  ✓ Screen capture through kmscap (KMS/DRM)"
    echo "  ✓ Keyboard and mouse through uinput"
    echo "  ✓ Length-prefixed protocol"
    echo ""
    echo "Run with: ./kallesync"
    echo "Press Ctrl+C to stop"
else
    echo "=== Linking Failed ==="
    exit 1
fi

# Cleanup object files (optional, comment out if you want to keep them for debugging)
echo "Cleaning up object files..."
rm -f "${OBJECT_FILES[@]}"

echo "Ready to run!"

# ============================================================================
# Build userside audio bridge (runs as user, links libpulse)
# ============================================================================
echo ""
echo "=== Building userside audio bridge ==="
mkdir -p userside
g++ -std=c++17 -O2 -o userside/audio userside/audio.cpp -lpulse-simple -lpulse
if [ $? -eq 0 ]; then
    echo "Audio bridge: userside/audio"
else
    echo "Warning: userside/audio failed to build — audio capture will not work"
fi

# ============================================================================
# Build setup_auth (creates /etc/kallesync/auth.key; install.sh runs it)
# ============================================================================
echo ""
echo "=== Building setup_auth ==="
g++ -std=c++17 -O2 -o setup_auth ../shared/crypto/setup_auth.cpp -lsodium
if [ $? -eq 0 ]; then
    echo "setup_auth: ./setup_auth"
else
    echo "Warning: setup_auth failed to build — install.sh can't create the auth key"
fi

# ============================================================================
# Build kmscap, the screen capture server (GPL-3.0, in kmscap/). KalleSync only
# talks to it over its socket. sudo ./install.sh installs it and kmscap.service.
# ============================================================================
echo ""
echo "=== Building kmscap ==="
if ! command -v cmake > /dev/null 2>&1; then
    echo "Warning: cmake not found — kmscap not built, screen capture will not work (see README)"
elif cmake -S kmscap -B kmscap/build -DCMAKE_BUILD_TYPE=Release -DKMSCAP_BUILD_TESTS=OFF > /dev/null &&
     cmake --build kmscap/build -j"$(nproc)" > /dev/null; then
    echo "kmscap: kmscap/build/kmscap (install it with: sudo ./install.sh)"
else
    echo "Warning: kmscap failed to build — screen capture will not work (see README for its packages)"
fi