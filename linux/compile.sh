#!/bin/bash

# Updated compile script for KalleSync Linux - Pure Binary Version
# This script should work without changes for the binary networking system

# Get the compiler and linker flags for GTKmm (if you're using the UI version)
# For command-line only version, you can remove GTKmm dependencies
CFLAGS=$(pkg-config --cflags gtkmm-3.0 2>/dev/null || echo "")
LIBS=$(pkg-config --libs gtkmm-3.0 2>/dev/null || echo "")

# Additional libraries needed
LIBS="$LIBS -lX11 -lXext -lasound -lpthread -lturbojpeg -lXfixes -lpam"

# Source files to compile (excluding headers)    chmod +x compile.sh
SOURCE_FILES=(
    "main.cpp"
    "config.cpp"
    "threadStructures.cpp"              # Main application with pure binary networking
    "capture.cpp"           #ScreenCapture.cpp    # Pure binary screen capture         # Settings management (unchanged)
    "SetSettings.cpp"       # System info gathering (unchanged)
    "frameComp.cpp"
    "udp.cpp"
    "udpServer.cpp"
    "Controls.cpp"
    "kbm.cpp"
    "memoryServer.cpp"
    "udpClient.cpp"
    "audio.cpp"
    "session.cpp"
    "launcher.cpp"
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
        obj="${src%.cpp}.o"
        echo "  $src -> $obj"
        g++ -c "$src" $CFLAGS -std=c++17 -O2 -o "$obj"
        if [ $? -ne 0 ]; then
            echo "Error compiling $src"
            exit 1
        fi
        OBJECT_FILES+=("$obj")
    else
        echo "Warning: Source file $src not found, skipping..."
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
    echo "  ✓ RGB screen capture (3 bytes per pixel)"
    echo "  ✓ Binary input simulation"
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