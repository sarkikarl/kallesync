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

## Done
- `SIGINT` and `SIGTERM` go to one handler, installed with `sigaction`. It only stores the signal number and sets `std::atomic<bool> g_running` to false. A `static_assert` checks that both atomics are lock-free, so the handler is async-signal-safe. `shutdownApplication()` now sets the same flag.
  - `SA_RESETHAND`: a second Ctrl+C or SIGTERM ends the program at once if the clean shutdown hangs.
  - No `SA_RESTART`: a blocking call fails with `EINTR` instead of resuming. Every wait also has a timeout, so the flag is seen whichever thread takes the signal. `udpServerGet` (shared/) treats `EINTR` like a timeout, not an error.
- `g_running` is declared in `main.h`. These check it:
  - the handshake waits: the handshake socket now has a 100 ms receive timeout;
  - `waitForSession`, so a stop doesn't wait out the 60 s GDM wait;
  - the main loop;
  - the capture and audio thread loops.
- Stopping mid-login doesn't restart GDM. Windows gets a "session failed" reply instead of waiting out its 90 s timeout. GDM autologin is still cleaned up. Before, SIGINT's `exit()` could leave it enabled.
- Capture and audio threads are no longer detached. Each runs in a `Worker` with a `done` flag. The main loop starts a new one only when the last one has finished, and reaps it first. The old check, on the thread state, could start a second thread before the first one published `TS_RUNNING`.
- Shutdown order after the main loop:
  1. Stop the audio bridge: `stopAudioBridge()` (launcher.cpp) sends SIGTERM and reaps it, with SIGKILL after 2 s. The bridge goes first because the audio thread may be blocked reading its socket.
  2. Join the capture and audio threads.
  3. Close the telemetry sockets.
  4. Unlink `/var/lib/kallesync/audio.sock`, whose path is now in `audio.h`.
  5. Exit 0, so systemd doesn't mark the unit failed.
- Stopping during the handshake wait also exits 0, after about 5 ms.
- The bridge gets `PR_SET_PDEATHSIG(SIGTERM)`, set after it drops privileges, so it can't outlive a crashed or killed backend.
- `ExecStopPost` stays in `kallesync.service`, as a fallback for a crash or SIGKILL.
- Tested:
  - The built `kallesync`, waiting for Windows: SIGTERM and SIGINT both print the reason and exit 0 in about 5 ms.
  - `stopAudioBridge` against a child that exits on SIGTERM (10 ms), one that ignores it (SIGKILL after 2 s), an exited child and pid -1: each was reaped and none was left behind.
  - The parent-death signal: the bridge stand-in is gone after its parent exits.
  - Not tested: a stop during a live session (capture, audio and bridge running). That needs a real Windows login.
