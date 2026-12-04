#pragma once
#include <sys/types.h>
#include <string>

struct SessionInfo {
    uid_t uid;
    gid_t gid;
    std::string xdg_runtime;   // e.g. "/run/user/1000"
    std::string pulse_server;  // e.g. "unix:/run/user/1000/pulse/native"
};

// Verify credentials via PAM. Returns true if username/password is valid.
bool pamAuthenticate(const char* username, const char* password);

// Enable GDM autologin for the user and restart GDM to start a session.
bool gdmStartSession(const char* username);

// Wait for the user's graphical session to be ready (polls for their desktop shell process).
// Returns true if session detected within timeout_sec.
bool waitForSession(const char* username, SessionInfo& info, int timeout_sec = 60);

// Apply session env vars (XDG_RUNTIME_DIR, PULSE_SERVER) to the current process
// so the audio bridge can reach the user's PulseAudio/PipeWire.
void applySessionEnv(const SessionInfo& info);

// Remove GDM autologin config. Call after session is established.
void gdmCleanupAutologin();
