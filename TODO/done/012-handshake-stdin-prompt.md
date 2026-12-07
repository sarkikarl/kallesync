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

## Done
- No prompt. After the login, Linux asks kmscap for the screen size, then again every second for up to 5 minutes, and stops at the first answer (`retryFor` in `linux/retry.h`). The first failure is logged with kmscap's reason, then one line every 30 s with the time left.
- While it waits, Linux sends the viewer a sealed "waiting for the screen" status every 10 s with the time left. So the viewer keeps waiting (its limit is 90 s from Linux's last message) and shows it.
- If no size comes in 5 minutes, Linux sends `login_ok = 0` with the new `LE_NO_SCREEN`, logs `ERROR: kmscap gave no screen size for 5 minutes`, and exits with code 1. systemd (`Restart=on-failure`) starts it again 5 s later. The viewer says the monitor may be off.
- A stop (SIGTERM or Ctrl+C) during the wait ends it within 100 ms. The viewer gets "session failed", and the backend exits 0.
- `getScreenSize` also refuses a size of 0, below 0 or over 65535.
- The handshake moved from `linux/main.cpp` to `linux/handshake.cpp`, with the changes from [015](015-handshake-hardening.md).
- Tested:
  - `linux/tests/test_retry.cpp`: success on the first and on a later try, giving up when the time is up, and stopping mid-wait.
  - End to end: the real `linux/handshake.cpp`, linked with stubs for PAM, the desktop session and kmscap, against a stand-in viewer in Python:
    - kmscap fails 3 times, then answers. The viewer gets "logging in", then "waiting for the screen, 300 s left", then after 3 s the config with 2560x1440 and the session keys. Exit 0.
    - kmscap never answers. The viewer gets 30 "waiting" statuses 10 s apart, counting down from 300 s. At 300 s it gets `LE_NO_SCREEN`, and the backend exits with code 1 after asking kmscap 301 times. The journal got 10 lines.
    - SIGTERM during the wait: the viewer gets "session failed", exit 0.
  - Not tested: a real monitor turned off, with kmscap.
