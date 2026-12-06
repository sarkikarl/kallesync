#include "launcher.h"

#include <unistd.h>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <sys/types.h>
#include <linux/limits.h>
#include <pwd.h>
#include <grp.h>

// Where install.sh puts the audio bridge (FHS: helper programs go in libexec).
static const char* INSTALLED_BRIDGE = "/usr/local/libexec/kallesync/audio";

pid_t launchAudioBridge(uid_t uid, gid_t gid,
                        const char* xdg_runtime,
                        const char* pulse_server) {
    // Run from the clone (start.sh): userside/audio next to this binary.
    // Installed (/usr/local/bin/kallesync): the copy in libexec.
    char self[PATH_MAX] = {};
    if (readlink("/proc/self/exe", self, sizeof(self) - 1) < 0) {
        perror("Launcher: readlink /proc/self/exe");
        return -1;
    }
    char* slash = strrchr(self, '/');
    if (slash) *(slash + 1) = '\0';

    char bridge_path[PATH_MAX];
    snprintf(bridge_path, sizeof(bridge_path), "%suserside/audio", self);
    if (access(bridge_path, X_OK) != 0)
        snprintf(bridge_path, sizeof(bridge_path), "%s", INSTALLED_BRIDGE);

    pid_t pid = fork();
    if (pid < 0) {
        perror("Launcher: fork");
        return -1;
    }

    if (pid == 0) {
        // Child: set environment for PipeWire/PulseAudio access
        if (xdg_runtime && xdg_runtime[0])
            setenv("XDG_RUNTIME_DIR", xdg_runtime, 1);
        if (pulse_server && pulse_server[0])
            setenv("PULSE_SERVER", pulse_server, 1);

        // Drop to user privileges so PipeWire session is accessible
        struct passwd* pw = getpwuid(uid);
        if (!pw || initgroups(pw->pw_name, gid) != 0 ||
            setgid(gid) != 0 || setuid(uid) != 0) {
            perror("Launcher: drop privileges");
            _exit(1);
        }
        execl(bridge_path, bridge_path, nullptr);
        fprintf(stderr, "Launcher: execl failed: %s\n", bridge_path);
        _exit(1);
    }

    printf("Launcher: audio bridge started (PID %d, uid=%u gid=%u)\n",
           (int)pid, uid, gid);
    return pid;
}
