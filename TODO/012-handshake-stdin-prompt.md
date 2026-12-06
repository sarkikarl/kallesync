# 012 — Handshake asks on stdin when the screen size is unknown

**Area:** linux · **Priority:** medium

## Problem
In `linux/main.cpp` (`handshakeInner`, step 7), if kmscap can't report the screen size, the backend prints `do you want to continure?(y/n)` and reads a character from `std::cin`.

The service has no terminal: systemd connects stdin to `/dev/null`. The read fails, `c` is never set, and the process almost always calls `exit(1)`. Windows then waits until its 90 s handshake timeout.

This happens whenever kmscap can't see the monitor at that moment. For example, the monitor is off, or GDM autologin is still changing the mode.

## Proposed fix
- Don't prompt. Use the 1920x1080 fallback and log a warning: the pointer range only sets precision, the compositor stretches it over the real screen (see `Controls.h`).
- Or retry `getScreenSize()` a few times over a couple of seconds before falling back.
- If a hard stop is wanted, send `login_ok = 0` with a new `LoginError` value so Windows shows a reason instead of timing out.
