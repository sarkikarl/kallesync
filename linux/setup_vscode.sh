#!/bin/bash

# Setup VS Code IntelliSense for KalleSync project

echo "=== Setting up VS Code IntelliSense ==="

# Create .vscode directory if it doesn't exist
mkdir -p .vscode

# Get GTKmm include paths from pkg-config
GTKMM_CFLAGS=$(pkg-config --cflags gtkmm-3.0 2>/dev/null)

if [ -z "$GTKMM_CFLAGS" ]; then
    echo "Warning: gtkmm-3.0 not found via pkg-config"
    echo "Installing may be required: sudo apt install libgtkmm-3.0-dev"
    INCLUDE_PATHS=""
else
    # Extract -I paths and format them for JSON
    INCLUDE_PATHS=$(echo "$GTKMM_CFLAGS" | tr ' ' '\n' | grep '^-I' | sed 's/-I/                "/' | sed 's/$/",/')
fi

# Write c_cpp_properties.json
cat > .vscode/c_cpp_properties.json << EOF
{
    "configurations": [
        {
            "name": "Linux",
            "includePath": [
                "\${workspaceFolder}/**",
$INCLUDE_PATHS
                "/usr/include"
            ],
            "defines": [],
            "compilerPath": "/usr/bin/g++",
            "cStandard": "c17",
            "cppStandard": "c++17",
            "intelliSenseMode": "linux-gcc-x64"
        }
    ],
    "version": 4
}
EOF

echo "Created .vscode/c_cpp_properties.json"

# Optionally create settings.json for better experience
cat > .vscode/settings.json << 'EOF'
{
    "C_Cpp.errorSquiggles": "enabled",
    "files.associations": {
        "*.h": "cpp",
        "*.hpp": "cpp"
    }
}
EOF

echo "Created .vscode/settings.json"

echo ""
echo "=== Setup Complete ==="
echo "Reload VS Code window (Ctrl+Shift+P -> 'Reload Window') to apply changes."
