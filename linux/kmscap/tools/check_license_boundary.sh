#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
#
# Checks that MIT code stays clear of the GPL server. Two modes:
#
#   check_license_boundary.sh compile_commands.json kmscap-client-binary source-dir
#     The MIT client: every header its sources include (as the compiler sees them, from
#     compile_commands.json) is either a system header or a file marked MIT, and none is
#     under src/ (the GPL server).
#
#   check_license_boundary.sh --kallesync compile_commands.json source-dir binary...
#     KalleSync (MIT, talks to kmscap only over its socket): no KalleSync source includes a
#     file under src/ or any GPL-marked file, and every kmscap file it includes is marked
#     MIT (in practice only protocol/).
#
# Both modes then check that the binaries contain no symbols from the server's namespace
# (kmscap::). source-dir is kmscap's folder; KalleSync's root is two levels up.
set -euo pipefail
mode=client
if [ "${1:-}" = "--kallesync" ]; then
    mode=kallesync
    shift
    db=$1 root=$(cd "$2" && pwd)
    bins=("${@:3}")
else
    db=$1 root=$(cd "$3" && pwd)
    bins=("$2")
fi
kallesync=$(cd "$root/../.." && pwd)
[ ${#bins[@]} -gt 0 ] || { echo "no binaries given"; exit 2; }

python3 - "$mode" "$db" "$root" "$kallesync" <<'EOF'
import json, os, shlex, subprocess, sys
mode, db, root, kallesync = sys.argv[1:5]
server_src = os.path.join(root, "src") + os.sep

def source_path(e):
    return os.path.realpath(os.path.join(e["directory"], e["file"]))

def is_client(e):
    return "/client/" in e["file"] or e["file"].endswith("frameComp.cpp")

def is_kallesync(e):
    p = source_path(e)
    return p.startswith(kallesync + os.sep) and not p.startswith(root + os.sep)

entries = [e for e in json.load(open(db)) if (is_client(e) if mode == "client" else is_kallesync(e))]
if not entries:
    sys.exit("no %s sources in %s" % (mode, db))

def included_files(e):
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
    return [os.path.realpath(os.path.join(e["directory"], f)) for f in files]

bad = []
ok = set()
for e in entries:
    for p in included_files(e):
        if p.startswith(server_src):
            bad.append("%s includes GPL server file %s" % (e["file"], p))
            continue
        local = p.startswith(kallesync + os.sep) or "/kallesync/" in p
        if not local:
            continue  # system / third-party header
        head = open(p, errors="replace").read(2048)
        mit = "SPDX-License-Identifier: MIT" in head
        if "SPDX-License-Identifier: GPL" in head:
            bad.append("%s includes %s, which is GPL-licensed" % (e["file"], p))
        elif mode == "client":
            if not mit and not p.endswith("frameComp.h") and not p.endswith("frameComp.cpp"):
                bad.append("%s includes %s, which has no MIT marker" % (e["file"], p))
            else:
                ok.add(p)
        elif p.startswith(root + os.sep):
            # KalleSync's own files are MIT through its LICENSE; kmscap's must say so.
            if not mit:
                bad.append("%s includes kmscap file %s, which has no MIT marker" % (e["file"], p))
            else:
                ok.add(p)
for p in sorted(ok):
    print("ok  %s" % os.path.relpath(p, kallesync))
if mode == "kallesync":
    print("checked %d KalleSync sources" % len(entries))
if bad:
    print("\n".join(sorted(set(bad))))
    sys.exit(1)
EOF

# KalleSync's files carry no SPDX line; KalleSync itself is MIT.
grep -q "MIT License" "$kallesync/LICENSE" || { echo "KalleSync LICENSE is not MIT"; exit 1; }

for bin in "${bins[@]}"; do
    # Not `nm | grep -q`: with pipefail, grep -q quitting early can make nm fail with
    # SIGPIPE and hide the very match it found.
    server_syms=$(nm -C "$bin" | grep "kmscap::" || true)
    if [ -n "$server_syms" ]; then
        echo "$bin contains server symbols:"
        echo "$server_syms" | head
        exit 1
    fi
done
if [ "$mode" = client ]; then
    echo "license boundary ok: client uses only MIT sources and no server code"
else
    echo "license boundary ok: KalleSync includes no server files and links no server code"
fi
