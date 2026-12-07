#pragma once
#include <atomic>

// True until SIGINT (Ctrl+C) or SIGTERM (systemctl stop) arrives, or shutdownApplication() is
// called. Every long-running loop checks it: the handshake waits, the main loop, and the capture
// and audio threads. main() then stops the audio bridge, joins the threads and cleans up.
extern std::atomic<bool> g_running;
