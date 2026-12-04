#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
#
# Checks that the MIT client stays clear of the GPL server:
#  1. every header the client's sources include (as the compiler sees them, from
#     compile_commands.json) is either a system header or a file marked MIT, and none is
#     under src/ (the GPL server);
#  2. the client binary contains no symbols from the server's namespace (kmscap::).
#
#   check_license_boundary.sh compile_commands.json kmscap-client-binary source-dir
set -euo pipefail
db=$1 bin=$2 root=$(cd "$3" && pwd)
kallesync=$(cd "$root/../.." && pwd)

python3 - "$db" "$root" "$kallesync" <<'EOF'
import json, os, shlex, subprocess, sys
db, root, kallesync = sys.argv[1:4]
entries = [e for e in json.load(open(db)) if "/client/" in e["file"] or e["file"].endswith("frameComp.cpp")]
if not entries:
    sys.exit("no client sources in compile_commands.json")
bad = []
for e in entries:
    args = e.get("arguments") or shlex.split(e["command"])
    # Replace the output with dependency generation.
    out = []
    skip = False
    for a in args:
        if skip:
            skip = False
            continue
        if a in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
            continue
        if a in ("-c", "-MD", "-MMD"):
            continue
        out.append(a)
    deps = subprocess.run(out + ["-M", "-MF", "/dev/stdout"], cwd=e["directory"], capture_output=True, text=True)
    if deps.returncode:
        sys.exit("dependency scan failed for %s:\n%s" % (e["file"], deps.stderr))
    files = deps.stdout.replace("\\\n", " ").split(":", 1)[1].split()
    for f in files:
        p = os.path.realpath(os.path.join(e["directory"], f))
        if p.startswith(os.path.join(root, "src") + os.sep):
            bad.append("%s includes GPL server file %s" % (e["file"], p))
            continue
        local = p.startswith(kallesync + os.sep) or "/kallesync/" in p
        if not local:
            continue  # system / third-party header
        head = open(p, errors="replace").read(2048)
        if "SPDX-License-Identifier: GPL" in head:
            bad.append("%s includes %s, which is GPL-licensed" % (e["file"], p))
        elif "SPDX-License-Identifier: MIT" not in head and not p.endswith("frameComp.h") and not p.endswith("frameComp.cpp"):
            bad.append("%s includes %s, which has no MIT marker" % (e["file"], p))
        else:
            print("ok  %s" % os.path.relpath(p, kallesync))
if bad:
    print("\n".join(bad))
    sys.exit(1)
EOF

# KalleSync's frameComp files carry no SPDX line; KalleSync itself is MIT.
grep -q "MIT License" "$kallesync/LICENSE" || { echo "KalleSync LICENSE is not MIT"; exit 1; }

if nm -C "$bin" | grep -q "kmscap::"; then
    echo "client binary contains server symbols:"
    nm -C "$bin" | grep "kmscap::" | head
    exit 1
fi
echo "license boundary ok: client uses only MIT sources and no server code"
