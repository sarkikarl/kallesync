# 004 — crypto/ exists twice (root + linux/crypto)

**Area:** linux, windows · **Priority:** medium

## Problem
When the repo was reorganized, `crypto/` was **copied** into `linux/crypto/` so both sides build without code changes:
- `linux/main.cpp` and `linux/threadStructures.h` include `"crypto/..."` (relative to `linux/`).
- `windows/config.h` and `windows/temp.h` include `"../crypto/..."`, and `Kallesync.vcxproj` references `..\crypto\`.

There are now two copies that can drift apart.

## Proposed fix
- Move `crypto/` into `shared/crypto/`.
- Update the includes: Linux `-I../shared`; Windows `#include "crypto/crypto.hpp"` with `..\shared` in AdditionalIncludeDirectories.
- Delete `linux/crypto/` and the root `crypto/`.
- Do this together with [003](003-deduplicate-shared-code.md).
