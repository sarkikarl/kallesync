#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
#
# End-to-end: start kmscap with a synthetic test pattern on a private socket, run
# kmscap-client against it with --verify-test-pattern, check colours after both the raw
# transport and KalleSync's network JPEG, and the frame accounting with a slow consumer.
#
#   e2e.sh SERVER CLIENT cpu|gpu FOURCC WORKDIR [extra server args...]
# Exit 77 = skipped (gpu mode without a usable GPU).
set -u
server=$1 client=$2 mode=$3 fmt=$4 dir=$5
shift 5

mkdir -p "$dir"
sock="$dir/kmscap.sock"
rm -f "$sock"

"$server" --socket "$sock" --test-pattern "$mode" --test-format "$fmt" --test-size 640x480 "$@" \
    >"$dir/server.log" 2>&1 &
pid=$!
trap 'kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null' EXIT

for _ in $(seq 50); do
    [ -S "$sock" ] && break
    sleep 0.1
done
if ! kill -0 "$pid" 2>/dev/null; then
    echo "server exited early:"; cat "$dir/server.log"; exit 1
fi

transports="auto"
[ "$mode" = gpu ] && transports="auto shm dmabuf"
seconds=2
case " $* " in *" --test-resize "*) seconds=3.5 ;; esac

for t in $transports; do
    out="$dir/client-$t.log"
    "$client" --socket "$sock" --seconds "$seconds" --transport "$t" --verify-test-pattern --quiet \
        --out-dir "$dir/$t" >"$out" 2>&1
    rc=$?
    cat "$out"
    if [ $rc -ne 0 ]; then
        if [ "$mode" = gpu ] && grep -q "server error [45]:" "$out"; then
            # No usable GPU / no DMA-BUF export here: not a failure of this program.
            if [ "$t" = auto ]; then echo "SKIP: GPU path unavailable"; exit 77; fi
            if [ "$t" = dmabuf ]; then echo "note: DMA-BUF transport unavailable on this GPU"; continue; fi
        fi
        echo "--- server log ---"; cat "$dir/server.log"
        exit 1
    fi
done

# A consumer slower than the screen (2 buffers, each held 40 ms): the frames the server cannot
# deliver must be reported as dropped, exactly. The client checks that every vblank came back
# as a frame or a dropped/missed count, and that none came twice.
out="$dir/client-slow.log"
"$client" --socket "$sock" --seconds 2 --buffers 2 --hold-ms 40 --verify-test-pattern --quiet \
    --out-dir "$dir/slow" >"$out" 2>&1
rc=$?
cat "$out"
if [ $rc -ne 0 ] || ! grep -Eq "accounting ok: .* [1-9][0-9]* dropped" "$out"; then
    echo "FAIL: slow consumer: dropped frames not reported exactly"
    echo "--- server log ---"; cat "$dir/server.log"
    exit 1
fi
exit 0
