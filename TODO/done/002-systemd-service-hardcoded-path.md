# 002 — systemd service has a hard-coded personal path

**Area:** linux · **Priority:** high

## Problem
`linux/kallesync.service` contains:
```
WorkingDirectory=/home/karl/nsaStorage/KalleSync/KalleSync-TelleConfigured
ExecStart=/home/karl/nsaStorage/KalleSync/KalleSync-TelleConfigured/kallesync
```
- This path is tied to one machine and one user, and it has nothing to do with this repo's layout.
- `install.sh` copies the file unchanged, so on any other machine the service points to a binary that doesn't exist.
- `main.cpp` opens `auth.key` relative to the working directory, so `WorkingDirectory` matters.

## Proposed fix
- Make the unit a template with an `@INSTALL_DIR@` placeholder and have `install.sh` fill it in with `sed` (it already knows `SCRIPT_DIR`).
- Or install to fixed paths: `/usr/local/bin/kallesync` and `/etc/kallesync/auth.key`.

## Done
Fixed: `kallesync.service` now has an `@INSTALL_DIR@` placeholder that `install.sh` fills in with the folder it runs from.

Later replaced by the second option (TODO 001): `install.sh` installs to `/usr/local/bin/kallesync` and `/etc/kallesync/`, so the service has fixed paths and no placeholder.
