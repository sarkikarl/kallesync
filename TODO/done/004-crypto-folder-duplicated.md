# 004 — crypto/ exists twice (root + linux/crypto)

**Area:** linux, windows · **Priority:** medium

## Problem
When the repo was reorganized, `crypto/` was **copied** into `linux/crypto/` so both sides build without code changes:
- `linux/main.cpp` and `linux/threadStructures.h` include `"crypto/..."` (relative to `linux/`).
- `windows/config.h` and `windows/temp.h` include `"../crypto/..."`, and `Kallesync.vcxproj` references `..\crypto\`.

There are now two copies, and they have started to drift: `linux/crypto/handshake.hpp` has a comment line the root copy lacks. `setup_auth.cpp` is only identical because it was copied over by hand.

## Proposed fix
- Move `crypto/` into `shared/crypto/`.
- Update the includes. Both sides already have `shared/` on the include path (done in [003](003-deduplicate-shared-code.md)), so Linux's `#include "crypto/..."` keeps working. Windows changes `"../crypto/..."` to `"crypto/..."`, and the `.vcxproj` points at `..\shared\crypto\`.
- Delete `linux/crypto/` and the root `crypto/`.

## Done
- `crypto/` is now `shared/crypto/`. It was made from `linux/crypto/`, whose `handshake.hpp` had the extra comment. The root `crypto/` and `linux/crypto/` are deleted.
- Linux: the includes are unchanged (`"crypto/..."` now resolves through `-I../shared`). `compile.sh` builds `setup_auth` from `../shared/crypto/setup_auth.cpp`.
- Windows: `config.h` and `temp.h` include `"crypto/..."` instead of `"../crypto/..."`. The `.vcxproj` and `.filters` point at `..\shared\crypto\`.
- The stale `crypto\handshake.hpp` entry in the Windows project is still there: see [008](../008-windows-project-cleanup.md).
