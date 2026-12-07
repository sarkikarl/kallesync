#!/bin/bash

# Setup VS Code IntelliSense for KalleSync project

echo "=== Setting up VS Code IntelliSense ==="

# Create .vscode directory if it doesn't exist
mkdir -p .vscode

# Write c_cpp_properties.json
cat > .vscode/c_cpp_properties.json << EOF
{
    "configurations": [
        {
            "name": "Linux",
            "includePath": [
                "\${workspaceFolder}/**",
                "\${workspaceFolder}/kmscap/protocol",
                "\${workspaceFolder}/../shared",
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
