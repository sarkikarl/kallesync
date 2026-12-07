#include "launcher.h"

#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <linux/limits.h>
#include <pwd.h>
#include <grp.h>

// Where install.sh puts the audio bridge (FHS: helper programs go in libexec).
static const char* INSTALLED_BRIDGE = "/usr/local/libexec/kallesync/audio";

pid_t launchAudioBridge(uid_t uid, gid_t gid,
                        const char* xdg_runtime,
                        const char* pulse_server) {
    // Run from a build, the bridge is next to this binary: kallesync-audio in the same
    // bin/ folder (CMake), or userside/audio (compile.sh).
    // Installed (/usr/local/bin/kallesync): the copy in libexec.
    char self[PATH_MAX] = {};
    if (readlink("/proc/self/exe", self, sizeof(self) - 1) < 0) {
        perror("Launcher: readlink /proc/self/exe");
        return -1;
    }
    char* slash = strrchr(self, '/');
    if (slash) *(slash + 1) = '\0';

    static const char* const BUILT_BRIDGES[] = { "kallesync-audio", "userside/audio" };
    char bridge_path[PATH_MAX] = {};
    for (const char* name : BUILT_BRIDGES) {
        snprintf(bridge_path, sizeof(bridge_path), "%s%s", self, name);
        if (access(bridge_path, X_OK) == 0) break;
        bridge_path[0] = '\0';
    }
    if (!bridge_path[0])
        snprintf(bridge_path, sizeof(bridge_path), "%s", INSTALLED_BRIDGE);

    pid_t parent = getpid();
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
        // If kallesync dies without stopping the bridge (crash, SIGKILL), the kernel sends the
        // bridge SIGTERM. Set after setuid(), which clears it; it survives execl(). The
        // getppid() check covers kallesync dying before this line.
        if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent) {
            _exit(1);
        }
        execl(bridge_path, bridge_path, nullptr);
        fprintf(stderr, "Launcher: execl failed: %s\n", bridge_path);
        _exit(1);
    }

    printf("Launcher: audio bridge %s started (PID %d, uid=%u gid=%u)\n",
           bridge_path, (int)pid, uid, gid);
    return pid;
}

// True once pid has exited and been reaped (or was reaped already).
static bool reaped(pid_t pid) {
    pid_t r;
    do {
        r = waitpid(pid, nullptr, WNOHANG);
    } while (r < 0 && errno == EINTR);
    return r == pid || (r < 0 && errno == ECHILD);
}

void stopAudioBridge(pid_t pid) {
    if (pid <= 0) return;

    // The bridge checks its stop flag after every 5 ms audio read, and every 200 ms while it
    // waits for the socket. Under systemd it got SIGTERM already: the whole cgroup does.
    kill(pid, SIGTERM);
    for (int waited = 0; waited < 2000; waited += 10) {
        if (reaped(pid)) {
            printf("Launcher: audio bridge stopped\n");
            return;
        }
        usleep(10000);
    }

    // Stuck in a read that never returns, e.g. PipeWire stopped delivering
    printf("Launcher: audio bridge (PID %d) did not stop, killing it\n", (int)pid);
    kill(pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
}
