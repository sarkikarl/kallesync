# 004 — crypto/ exists twice (root + linux/crypto)

**Area:** linux, windows · **Priority:** medium

## Problem
When the repo was reorganized, `crypto/` was **copied** into `linux/crypto/` so both sides build without code changes:
- `linux/main.cpp` and `linux/threadStructures.h` include `"crypto/..."` (relative to `linux/`).
- `windows/config.h` and `windows/temp.h` include `"../crypto/..."`, and `Kallesync.vcxproj` references `..\crypto\`.

There are now two copies, and they have started to drift: `linux/crypto/handshake.hpp` has a comment line the root copy lacks. `setup_auth.cpp` is only identical because it was copied over by hand.

## Proposed fix
- Move `crypto/` into `shared/crypto/`.
- Update the includes: Linux `-I../shared`; Windows `#include "crypto/crypto.hpp"` with `..\shared` in AdditionalIncludeDirectories.
- Delete `linux/crypto/` and the root `crypto/`.
- Do this together with [003](003-deduplicate-shared-code.md).
