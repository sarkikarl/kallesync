#include "session.h"
#include "main.h"

#include <security/pam_appl.h>
#include <pwd.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <sys/stat.h>
#include <fstream>
#include <sstream>

// ===========================================================================
// PAM Authentication
// ===========================================================================

struct PamCreds {
    const char* password;
};

static int pam_conv_fn(int num_msg, const struct pam_message** msg,
                       struct pam_response** resp, void* appdata) {
    auto* creds = static_cast<PamCreds*>(appdata);
    auto* replies = static_cast<struct pam_response*>(
        calloc(num_msg, sizeof(struct pam_response)));
    if (!replies) return PAM_BUF_ERR;

    for (int i = 0; i < num_msg; i++) {
        if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF ||
            msg[i]->msg_style == PAM_PROMPT_ECHO_ON) {
            replies[i].resp = strdup(creds->password);
        }
    }
    *resp = replies;
    return PAM_SUCCESS;
}

bool pamAuthenticate(const char* username, const char* password) {
    PamCreds creds = { password };
    struct pam_conv conv = { pam_conv_fn, &creds };
    pam_handle_t* pamh = nullptr;

    int ret = pam_start("login", username, &conv, &pamh);
    if (ret != PAM_SUCCESS) {
        printf("Session: pam_start failed: %s\n", pam_strerror(pamh, ret));
        return false;
    }

    ret = pam_authenticate(pamh, 0);
    if (ret != PAM_SUCCESS) {
        printf("Session: pam_authenticate failed: %s\n", pam_strerror(pamh, ret));
        pam_end(pamh, ret);
        return false;
    }

    ret = pam_acct_mgmt(pamh, 0);
    if (ret != PAM_SUCCESS) {
        printf("Session: pam_acct_mgmt failed: %s\n", pam_strerror(pamh, ret));
        pam_end(pamh, ret);
        return false;
    }

    pam_end(pamh, PAM_SUCCESS);
    printf("Session: PAM authentication successful for %s\n", username);
    return true;
}

// ===========================================================================
// GDM Session Management
// ===========================================================================

static const char* findGdmConfig() {
    if (access("/etc/gdm3/custom.conf", F_OK) == 0) return "/etc/gdm3/custom.conf";
    if (access("/etc/gdm/custom.conf", F_OK) == 0)  return "/etc/gdm/custom.conf";
    return nullptr;
}

static std::string gdm_backup_path;

bool gdmStartSession(const char* username) {
    const char* conf = findGdmConfig();
    if (!conf) {
        printf("Session: GDM config not found\n");
        return false;
    }

    // Back up original config
    gdm_backup_path = std::string(conf) + ".kallesync.bak";

    std::ifstream in(conf);
    std::string original((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
    in.close();

    std::ofstream bak(gdm_backup_path);
    bak << original;
    bak.close();

    // Write config with autologin enabled
    std::ofstream out(conf);
    out << "[daemon]\n"
        << "AutomaticLoginEnable=True\n"
        << "AutomaticLogin=" << username << "\n\n";
    out.close();

    printf("Session: GDM autologin enabled for %s, restarting GDM...\n", username);

    // Restart GDM to trigger autologin
    int ret = system("systemctl restart gdm 2>/dev/null || systemctl restart gdm3 2>/dev/null");
    if (ret != 0) {
        printf("Session: Warning: GDM restart returned %d\n", ret);
        // Don't fail here — GDM might still be restarting
    }

    return true;
}

void gdmCleanupAutologin() {
    if (gdm_backup_path.empty()) return;

    const char* conf = findGdmConfig();
    if (!conf) return;

    std::ifstream bak(gdm_backup_path);
    if (bak.good()) {
        std::string original((std::istreambuf_iterator<char>(bak)),
                              std::istreambuf_iterator<char>());
        bak.close();

        std::ofstream out(conf);
        out << original;
        out.close();

        unlink(gdm_backup_path.c_str());
        printf("Session: GDM autologin disabled, original config restored\n");
    }
    gdm_backup_path.clear();
}

// ===========================================================================
// Session Detection
// ===========================================================================

// Read a specific environment variable from a process's /proc/<pid>/environ
static bool readProcEnv(pid_t pid, const char* var_name, std::string& value) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/environ", pid);

    FILE* f = fopen(path, "r");
    if (!f) return false;

    std::string env;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        env.append(buf, n);
    }
    fclose(f);

    // Parse NUL-separated entries
    size_t name_len = strlen(var_name);
    size_t pos = 0;
    while (pos < env.size()) {
        size_t end = env.find('\0', pos);
        if (end == std::string::npos) end = env.size();

        if ((end - pos) > name_len + 1 &&
            env.compare(pos, name_len, var_name) == 0 &&
            env[pos + name_len] == '=') {
            value = env.substr(pos + name_len + 1, end - pos - name_len - 1);
            return true;
        }
        pos = end + 1;
    }
    return false;
}

// Find a user process and extract session environment variables
static bool findUserSessionEnv(uid_t uid, SessionInfo& info) {
    const char* targets[] = {
        "gnome-shell", "gnome-session-b", "kwin_wayland",
        "plasmashell", "xfce4-session", "cinnamon"
    };

    for (const char* target : targets) {
        char cmd[128];
        snprintf(cmd, sizeof(cmd), "pgrep -u %u -o %s 2>/dev/null", uid, target);
        FILE* fp = popen(cmd, "r");
        if (!fp) continue;

        char pidbuf[32] = {};
        if (!fgets(pidbuf, sizeof(pidbuf), fp)) { pclose(fp); continue; }
        pclose(fp);

        pid_t pid = atoi(pidbuf);
        if (pid <= 0) continue;

        // The session is ready once the user's desktop shell runs with an XDG_RUNTIME_DIR
        // (set by systemd-logind at login). That is all the audio bridge needs; screen
        // capture (kmscap) and input (uinput) don't depend on the session.
        std::string xdg_runtime, pulse;
        bool has_runtime = readProcEnv(pid, "XDG_RUNTIME_DIR", xdg_runtime) && !xdg_runtime.empty();
        readProcEnv(pid, "PULSE_SERVER", pulse);

        if (has_runtime) {
            info.xdg_runtime  = xdg_runtime;
            info.pulse_server = pulse;

            // If no explicit PULSE_SERVER, construct from XDG_RUNTIME_DIR
            if (pulse.empty() && !xdg_runtime.empty()) {
                std::string pw_path = xdg_runtime + "/pulse/native";
                struct stat st;
                if (stat(pw_path.c_str(), &st) == 0) {
                    info.pulse_server = "unix:" + pw_path;
                }
            }

            printf("Session: Found session — %s (pid %d), XDG_RUNTIME_DIR=%s\n",
                   target, (int)pid, xdg_runtime.c_str());
            return true;
        }
    }
    return false;
}

bool waitForSession(const char* username, SessionInfo& info, int timeout_sec) {
    struct passwd* pw = getpwnam(username);
    if (!pw) {
        printf("Session: User %s not found\n", username);
        return false;
    }

    info.uid = pw->pw_uid;
    info.gid = pw->pw_gid;

    printf("Session: Waiting for graphical session for %s (uid=%u)...\n",
           username, info.uid);

    for (int i = 0; i < timeout_sec * 2; i++) {
        if (findUserSessionEnv(info.uid, info)) {
            return true;
        }
        if (!g_running) {
            printf("Session: stop requested, no longer waiting\n");
            return false;
        }
        usleep(500000); // 500ms poll interval
    }

    printf("Session: Timed out after %d seconds\n", timeout_sec);
    return false;
}

void applySessionEnv(const SessionInfo& info) {
    if (!info.xdg_runtime.empty())
        setenv("XDG_RUNTIME_DIR", info.xdg_runtime.c_str(), 1);
    if (!info.pulse_server.empty())
        setenv("PULSE_SERVER", info.pulse_server.c_str(), 1);

    printf("Session: Environment applied — XDG_RUNTIME_DIR=%s\n", info.xdg_runtime.c_str());
}
