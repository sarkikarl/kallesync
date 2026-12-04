#pragma once
#include <sys/types.h>

// Forks a child with the given user's UID/GID and session environment.
// Child executes userside/audio — PipeWire monitor → Unix socket bridge.
// Returns child PID, or -1 on failure.
pid_t launchAudioBridge(uid_t uid, gid_t gid,
                        const char* xdg_runtime,
                        const char* pulse_server,
                        const char* display);
