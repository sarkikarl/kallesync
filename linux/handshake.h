#pragma once
#include "session.h"

enum class HandshakeResult {
    Ok,        // a viewer logged in: session filled in, g_sessionKeys, the viewer's ports and
               // the input device set up
    Stopped,   // SIGINT or SIGTERM came (g_running is false)
    Failed,    // can't go on: the auth key or the handshake port is unusable, or kmscap gave
               // no screen size for 5 minutes. main() exits with an error.
};

// Waits on handshakePortRec for the Windows viewer at winIp and logs it in. Failed logins
// and bad packets don't end the wait. Returns once a viewer is logged in, the program is
// stopped, or something fatal happened (it prints what).
HandshakeResult runHandshake(SessionInfo& session);
