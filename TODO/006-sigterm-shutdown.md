# 006 — Clean shutdown on SIGTERM (systemctl stop)

**Area:** linux · **Priority:** medium

## Problem
- `linux/main.cpp` installs a handler for `SIGINT` only. `systemctl stop` sends `SIGTERM`, so the process dies without running `shutdownApplication()`.
- `signalHandler` calls `printf` and `exit()`, which are not async-signal-safe.
- Capture and audio threads are detached and never joined.
- The audio socket is only cleaned up by `ExecStopPost` in the service file.

## Proposed fix
- Handle both `SIGINT` and `SIGTERM`. The handler should only set a `std::atomic<bool> g_running`.
- The main loop checks the flag, tells the threads to stop, joins them, closes sockets and unlinks `/var/lib/kallesync/audio.sock`.
- Make sure the userside audio bridge child process is stopped too.
