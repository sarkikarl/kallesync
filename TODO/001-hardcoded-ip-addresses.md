# 001 — Hard-coded IP addresses, ports and resolution

**Area:** linux, windows · **Priority:** high

## Problem
Network settings are compiled into the code, so anyone else has to edit source files and rebuild:
- `linux/config.cpp`: `winIp = "192.168.1.101"` and all ports (55059, 55069, 55070, 55071, 55079, 55080)
- `windows/config.cpp`: `linuxIP = "192.168.1.69"`, handshake ports, `linuxWidth/Height = 1920x1080`

The comment in `linux/config.cpp` (`InitConfig`) already says these should come from a preloaded config.

## Proposed fix
- Load from a config file (e.g. `kallesync.conf` / `settings.kalle`) with CLI flags to override (`--win-ip`, `--port-base`).
- Keep the current values as defaults.
- Windows: prompt for the Linux IP, or read it from a config file next to the exe.
- Resolution: send the capture size in the handshake instead of hard-coding it.

## Done when
A fresh clone works on a different LAN without editing any `.cpp` file.
