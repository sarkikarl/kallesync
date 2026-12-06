# 009 — Remove dead files and scratch notes

**Area:** both · **Priority:** low

Files that are not built, or are leftovers:
- `linux/oldmain.cpp`: old entry point, not in `compile.sh`.
- `linux/protocol.h.bak`: backup copy.
- `linux/notes/*`: scratch snippets (`New Text Document*.txt`, `clipboard.txt`) and a cursor debug dump (`cursors.txt`).
- `linux/userside/launcher.cpp`: standalone launcher that seems to be replaced by `linux/launcher.cpp`. It also calls `execl("./audio", ip, port, nullptr)`, which passes `ip` as `argv[0]`, while `userside/audio.cpp` takes no arguments.
- `archive/chacha20testingold/`: old crypto experiments.

Once git history exists, delete them (git keeps the history), or move anything worth keeping into `docs/`.

## Done
All of the above are deleted, `archive/` included. `linux/userside/launcher.cpp` had been renamed `stray-launcher.cpp` before it was removed. Left over in `windows/`: see [008](../008-windows-project-cleanup.md).
