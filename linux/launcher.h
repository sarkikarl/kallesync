#pragma once
#include <sys/types.h>

// Forks a child with the given user's UID/GID and session environment.
// Child executes userside/audio — PipeWire monitor → Unix socket bridge.
// Returns child PID, or -1 on failure.
pid_t launchAudioBridge(uid_t uid, gid_t gid,
                        const char* xdg_runtime,
                        const char* pulse_server);

// Stops the bridge launchAudioBridge started and reaps it: SIGTERM, then SIGKILL if it is
// still running after 2 s. Does nothing for pid <= 0.
void stopAudioBridge(pid_t pid);
