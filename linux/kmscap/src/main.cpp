// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// kmscap: video-only KMS/DRM screen capture server. Serves frames to local clients over a
// Unix domain socket (see PROTOCOL.md). No input handling of any kind.
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <list>
#include <memory>
#include <string>
#include <vector>

#include <drm_fourcc.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "caps.h"
#include "gpu.h"
#include "kmscap_protocol.h"
#include "monitors.h"
#include "reader.h"
#include "session.h"
#include "util.h"

using namespace kmscap;

namespace {

struct Args {
    std::string socket_path;
    std::vector<uid_t> allow_uids;
    bool list = false;
    bool check = false;
    ServerConfig cfg;
};

void usage() {
    std::printf(
        "kmscap %s: KMS/DRM screen capture server (video only)\n"
        "\n"
        "Usage: kmscap [options]\n"
        "  --socket PATH        socket to listen on (default $XDG_RUNTIME_DIR/" KMSCAP_SOCKET_NAME
        ",\n"
        "                       or /run/kmscap/" KMSCAP_SOCKET_NAME " as root)\n"
        "  --allow-uid UID      also accept clients running as UID (repeatable). By default only\n"
        "                       the server's own user and root may connect.\n"
        "  --list               print the monitors and exit\n"
        "  --check              check permissions and GPU support for each monitor, then exit\n"
        "  -v, --verbose        debug logging       -q, --quiet   warnings and errors only\n"
        "  --version, --help\n"
        "\n"
        "Testing without KMS access (no CAP_SYS_ADMIN needed):\n"
        "  --test-pattern cpu|gpu   serve a synthetic monitor instead of the real ones\n"
        "  --test-size WxH          (default 1920x1080)    --test-fps N  (default 60)\n"
        "  --test-format FOURCC     source format, e.g. XR24, XB24, AR24, XR30 (default XR24)\n"
        "  --test-resize SECONDS    switch resolution this often\n"
        "  --test-device PATH       render node for --test-pattern gpu\n"
        "\n"
        "Permissions: see README.md. In short, the binary needs CAP_SYS_ADMIN\n"
        "(sudo setcap cap_sys_admin+p kmscap) and the user needs access to /dev/dri/card*.\n",
        KMSCAP_VERSION_STRING);
}

uint32_t parse_fourcc(const std::string& s) {
    if (s.size() != 4) return 0;
    return KMSCAP_FOURCC(s[0], s[1], s[2], s[3]);
}

bool parse_args(int argc, char** argv, Args& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "kmscap: %s needs a value\n", arg.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--socket") a.socket_path = value();
        else if (arg == "--allow-uid") a.allow_uids.push_back(static_cast<uid_t>(std::stoul(value())));
        else if (arg == "--list") a.list = true;
        else if (arg == "--check") a.check = true;
        else if (arg == "-v" || arg == "--verbose") set_log_level(LogLevel::Debug);
        else if (arg == "-q" || arg == "--quiet") set_log_level(LogLevel::Warn);
        else if (arg == "--test-pattern") {
            const std::string m = value();
            if (m != "cpu" && m != "gpu") {
                std::fprintf(stderr, "kmscap: --test-pattern takes cpu or gpu\n");
                return false;
            }
            a.cfg.synthetic = true;
            a.cfg.synth.gpu = m == "gpu";
        } else if (arg == "--test-size") {
            unsigned w = 0, h = 0;
            if (std::sscanf(value().c_str(), "%ux%u", &w, &h) != 2 || w < 64 || h < 64 || w > 16384 || h > 16384) {
                std::fprintf(stderr, "kmscap: --test-size takes WxH\n");
                return false;
            }
            a.cfg.synth.width = w & ~7u;
            a.cfg.synth.height = h & ~7u;
        } else if (arg == "--test-fps") a.cfg.synth.fps = static_cast<uint32_t>(std::max(1, std::atoi(value().c_str())));
        else if (arg == "--test-format") {
            a.cfg.synth.fourcc = parse_fourcc(value());
            if (!a.cfg.synth.fourcc) {
                std::fprintf(stderr, "kmscap: --test-format takes a 4-letter DRM fourcc such as XR24\n");
                return false;
            }
        } else if (arg == "--test-resize") a.cfg.synth.resize_every_s = std::atof(value().c_str());
        else if (arg == "--test-device") a.cfg.synth.device = value();
        else if (arg == "--version") {
            std::printf("kmscap %s (protocol %u)\n", KMSCAP_VERSION_STRING, KMSCAP_PROTOCOL_VERSION);
            std::exit(0);
        } else if (arg == "-h" || arg == "--help") {
            usage();
            std::exit(0);
        } else {
            std::fprintf(stderr, "kmscap: unknown option %s (see --help)\n", arg.c_str());
            return false;
        }
    }
    return true;
}

void print_monitors(const std::vector<MonitorDesc>& ms) {
    std::printf("%-3s %-7s %-12s %-12s %-11s %-10s %-9s %s\n", "#", "card", "driver", "connector", "status", "mode",
                "refresh", "monitor");
    for (size_t i = 0; i < ms.size(); ++i) {
        const auto& m = ms[i];
        const char* status = m.active ? "active" : m.connected ? "connected" : "-";
        std::string mode = m.active ? strfmt("%ux%u", m.width, m.height) : "-";
        std::string rate = m.active ? strfmt("%.3f", m.refresh_mhz / 1000.0) : "-";
        std::printf("%-3zu %-7s %-12s %-12s %-11s %-10s %-9s %s%s%s\n", i, m.card.c_str(), m.driver.c_str(),
                    m.name.c_str(), status, mode.c_str(), rate.c_str(), m.description.c_str(), m.hdr ? " [HDR]" : "",
                    m.is_default ? " [default]" : "");
    }
    if (ms.empty()) std::printf("(no DRM connectors found; is /dev/dri accessible?)\n");
}

int run_check() {
    int problems = 0;
    std::printf("CAP_SYS_ADMIN permitted: %s\n", caps::have_sys_admin() ? "yes" : "NO");
    if (!caps::have_sys_admin()) {
        std::printf("  -> frames cannot be read. Run: sudo setcap cap_sys_admin+p %s\n",
                    std::filesystem::read_symlink("/proc/self/exe").c_str());
        ++problems;
    }
    const auto ms = enumerate_monitors();
    print_monitors(ms);
    for (const auto& m : ms) {
        if (!m.active) continue;
        std::printf("\n%s:%s (%s):\n", m.card.c_str(), m.name.c_str(), m.driver.c_str());
        std::string err;
        bool perm = false;
        auto r = make_kms_reader(m, err, &perm);
        if (!r) {
            std::printf("  capture: FAILED: %s\n", err.c_str());
            ++problems;
            continue;
        }
        Scanout s;
        if (r->sample(s, err) == ReadStatus::Ok && r->resolve(s, true, err) == ReadStatus::Ok) {
            std::printf("  capture: ok, %ux%u @ %.3f Hz, %zu plane(s) in use\n", s.width, s.height, s.refresh_mhz / 1000.0,
                        s.layers.size());
            for (const auto& l : s.layers)
                if (l.fb)
                    std::printf("    plane %u: fb %u %ux%u %s %s, %d buffer plane(s)\n", l.plane_id, l.fb_id,
                                l.fb->width, l.fb->height, fourcc_name(l.fb->fourcc).c_str(),
                                modifier_name(l.fb->modifier).c_str(), l.fb->planes);
            std::printf("    cursor: %s\n", s.cursor.visible ? strfmt("%ux%u at %d,%d", s.cursor.src_w, s.cursor.src_h,
                                                                        s.cursor.x, s.cursor.y).c_str()
                                                              : "not on a cursor plane right now");
        } else {
            std::printf("  capture: FAILED to read planes: %s\n", err.c_str());
            ++problems;
        }
        if (r->gpu_fd() < 0) {
            std::printf("  GPU: none (CPU path: linear framebuffers only, shared memory only)\n");
            continue;
        }
        auto gpu = Gpu::create(r->gpu_fd(), err);
        if (!gpu) {
            std::printf("  GPU: FAILED: %s (CPU path will be used)\n", err.c_str());
            continue;
        }
        std::printf("  GPU: %s\n", gpu->description().c_str());
        Gpu::Target t;
        if (gpu->can_export_dmabuf() && gpu->create_dmabuf_target(s.width ? s.width : 64, s.height ? s.height : 64, false, t, err)) {
            std::printf("  DMA-BUF output: yes (linear, stride %u)\n", t.stride);
            if (!s.layers.empty() && gpu->draw(s, t, true, err)) std::printf("  GPU import + composite: ok\n");
            else if (!s.layers.empty()) {
                std::printf("  GPU import + composite: FAILED: %s\n", err.c_str());
                ++problems;
            }
            gpu->destroy_target(t);
        } else {
            std::printf("  DMA-BUF output: no (%s); shared memory will be used\n", err.c_str());
        }
    }
    std::printf("\n%s\n", problems ? "problems found (see above)" : "all good");
    return problems ? 1 : 0;
}

std::string default_socket_path() {
    if (const char* rd = getenv("XDG_RUNTIME_DIR"); rd && *rd) return std::string(rd) + "/" KMSCAP_SOCKET_NAME;
    if (geteuid() == 0) {
        mkdir("/run/kmscap", 0755);
        return "/run/kmscap/" KMSCAP_SOCKET_NAME;
    }
    return {};
}

Fd make_listen_socket(const std::string& path, bool open_to_others) {
    sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) {
        LOG_E("socket path too long: %s", path.c_str());
        return {};
    }
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);

    // A live server already there? Then do not steal its socket.
    {
        Fd probe(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0));
        if (connect(probe.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            LOG_E("another kmscap is already serving %s", path.c_str());
            return {};
        }
    }
    unlink(path.c_str());

    Fd s(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0));
    const mode_t old = umask(0077);
    const int b = bind(s.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    umask(old);
    if (b != 0) {
        LOG_E("cannot bind %s: %s", path.c_str(), std::strerror(errno));
        return {};
    }
    // Access is checked per connection with SO_PEERCRED; the file mode is a first fence.
    chmod(path.c_str(), open_to_others ? 0666 : 0600);
    if (listen(s.get(), 16) != 0) {
        LOG_E("listen: %s", std::strerror(errno));
        return {};
    }
    return s;
}

Fd make_uevent_socket() {
    Fd s(socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT));
    if (!s.valid()) return {};
    sockaddr_nl sa{};
    sa.nl_family = AF_NETLINK;
    sa.nl_groups = 1;  // kernel uevents
    if (bind(s.get(), reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0) return {};
    return s;
}

// True if any queued uevent is from the DRM subsystem (connector hotplug, mode change).
bool drain_uevents(int fd) {
    bool drm = false;
    char buf[8192];
    for (;;) {
        const ssize_t n = recv(fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (n <= 0) break;
        buf[n] = 0;
        for (ssize_t i = 0; i < n; i += static_cast<ssize_t>(std::strlen(buf + i)) + 1)
            if (std::strcmp(buf + i, "SUBSYSTEM=drm") == 0) drm = true;
    }
    return drm;
}

}  // namespace

int main(int argc, char** argv) {
    Args args;
    if (!parse_args(argc, argv, args)) return 2;
    pthread_setname_np(pthread_self(), "main");

    if (args.list) {
        print_monitors(enumerate_monitors());
        return 0;
    }

    // Socket first (as root it may need to create /run/kmscap), then drop capabilities.
    Fd listener;
    if (!args.check) {
        if (args.socket_path.empty()) args.socket_path = default_socket_path();
        if (args.socket_path.empty()) {
            LOG_E("XDG_RUNTIME_DIR is not set; pass --socket PATH");
            return 1;
        }
        listener = make_listen_socket(args.socket_path, !args.allow_uids.empty());
        if (!listener.valid()) return 1;
    }

    const bool admin = caps::init();
    if (args.check) return run_check();

    if (!admin && !args.cfg.synthetic) {
        LOG_W("CAP_SYS_ADMIN is not permitted: clients will get a permission error. "
              "Run 'sudo setcap cap_sys_admin+p %s' (see README), or use --test-pattern to test without it.",
              std::filesystem::read_symlink("/proc/self/exe").c_str());
    }

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGHUP);
    pthread_sigmask(SIG_BLOCK, &mask, nullptr);  // inherited by session threads
    signal(SIGPIPE, SIG_IGN);
    Fd sigfd(signalfd(-1, &mask, SFD_CLOEXEC));
    Fd uevents = make_uevent_socket();
    if (!uevents.valid()) LOG_W("no uevent socket (%s); hotplug is noticed only when a CRTC stops", std::strerror(errno));
    Fd reap(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));

    if (args.cfg.synthetic) {
        LOG_I("serving a synthetic %s test pattern %ux%u @ %u fps", args.cfg.synth.gpu ? "GPU" : "CPU",
              args.cfg.synth.width, args.cfg.synth.height, args.cfg.synth.fps);
    } else {
        for (const auto& m : enumerate_monitors())
            if (m.active)
                LOG_I("monitor %s:%s %ux%u@%.2f %s%s", m.card.c_str(), m.name.c_str(), m.width, m.height,
                      m.refresh_mhz / 1000.0, m.description.c_str(), m.is_default ? " (default)" : "");
    }
    LOG_I("listening on %s", args.socket_path.c_str());

    std::list<std::unique_ptr<Session>> sessions;
    int next_id = 1;
    bool running = true;
    while (running) {
        pollfd pfd[4] = {{listener.get(), POLLIN, 0}, {sigfd.get(), POLLIN, 0}, {reap.get(), POLLIN, 0},
                         {uevents.get(), POLLIN, 0}};
        const int r = poll(pfd, uevents.valid() ? 4 : 3, -1);
        if (r < 0) {
            if (errno == EINTR) continue;
            LOG_E("poll: %s", std::strerror(errno));
            break;
        }
        if (pfd[1].revents & POLLIN) {
            signalfd_siginfo si{};
            if (read(sigfd.get(), &si, sizeof(si)) > 0) LOG_I("signal %u: shutting down", si.ssi_signo);
            running = false;
        }
        if (pfd[2].revents & POLLIN) {
            uint64_t v;
            while (read(reap.get(), &v, sizeof(v)) > 0) {
            }
            for (auto it = sessions.begin(); it != sessions.end();) {
                if ((*it)->finished()) {
                    (*it)->join();
                    it = sessions.erase(it);
                } else {
                    ++it;
                }
            }
        }
        if (uevents.valid() && (pfd[3].revents & POLLIN) && drain_uevents(uevents.get())) {
            LOG_I("DRM hotplug event");
            for (auto& s : sessions) s->notify_hotplug();
        }
        if (pfd[0].revents & POLLIN) {
            Fd c(accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC));
            if (!c.valid()) continue;
            ucred cred{};
            socklen_t len = sizeof(cred);
            if (getsockopt(c.get(), SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) continue;
            const bool allowed = cred.uid == getuid() || cred.uid == 0 ||
                                 std::find(args.allow_uids.begin(), args.allow_uids.end(), cred.uid) != args.allow_uids.end();
            if (!allowed) {
                LOG_W("refusing client uid %u pid %d (use --allow-uid)", static_cast<unsigned>(cred.uid), cred.pid);
                kmscap_error e{};
                kmscap_init_header(&e.h, KMSCAP_MSG_ERROR, sizeof(e));
                e.code = KMSCAP_ERR_PERMISSION;
                copy_str(e.message, "this user may not use this kmscap server");
                send(c.get(), &e, sizeof(e), MSG_NOSIGNAL | MSG_DONTWAIT);
                continue;
            }
            auto s = std::make_unique<Session>(std::move(c), next_id++, cred.uid, cred.pid, args.cfg, reap.get());
            s->start();
            sessions.push_back(std::move(s));
        }
    }

    for (auto& s : sessions) s->request_stop();
    sessions.clear();  // joins
    unlink(args.socket_path.c_str());
    return 0;
}
