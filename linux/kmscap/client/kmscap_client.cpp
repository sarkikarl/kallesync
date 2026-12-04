// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
//
// kmscap-client: test client for the kmscap capture server.
//
// It connects to the server's Unix socket, receives frames for a few seconds, turns every
// frame into exactly what KalleSync sends over the network (linux/capture.cpp:
// compress_frame(data, w, h, TJPF_RGBX, quality) on B,G,R,X bytes with stride w*4), prints
// resolution, format, frame rate and capture-to-client latency, and writes one frame to disk.
//
// License boundary: this file is MIT. It talks to the GPL server only through the socket
// protocol. It includes the MIT protocol headers (protocol/), KalleSync's MIT frameComp.h,
// TurboJPEG and system headers, and links nothing from the server. tools/check_license_boundary.sh
// verifies that at build time.
//
// Files written to --out-dir:
//   frame_network.jpg   the exact JPEG bytes KalleSync's sendFrame() would encrypt and send.
//                       A normal image viewer shows red and blue swapped; that is expected
//                       (B,G,R,X bytes tagged TJPF_RGBX, undone by the Windows viewer).
//   frame_viewer.jpg    frame_network.jpg decoded the way the Windows viewer does
//                       (TJPF_BGRX into an R8G8B8A8 texture), saved again: colours correct.
//   frame_lossless.ppm  the raw captured pixels, before JPEG, for checking colours exactly.

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <linux/dma-buf.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <sys/un.h>
#include <time.h>
#include <turbojpeg.h>
#include <unistd.h>

#include "frameComp.h"  // KalleSync (MIT): CompressedFrame, compress_frame()
#include "kmscap_ipc.h"
#include "kmscap_protocol.h"

namespace fs = std::filesystem;

namespace {

// KalleSync constants (linux/udp.cpp, crypto/crypto.hpp, threadStructures.cpp).
constexpr int kKalleSyncQuality = 95;
constexpr int kNetworkPixelFormat = TJPF_RGBX;  // B,G,R,X bytes tagged RGBX: see header comment
constexpr size_t kCryptoOverhead = 28;          // nonce 12 + tag 16
constexpr size_t kChunkPayload = 1400;

int64_t now_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}
double ms(int64_t ns) { return static_cast<double>(ns) / 1e6; }

std::string fourcc_str(uint32_t f) {
    std::string s(4, '?');
    for (int i = 0; i < 4; ++i) {
        const char c = static_cast<char>((f >> (8 * i)) & 0xff);
        if (c >= 0x20 && c < 0x7f) s[static_cast<size_t>(i)] = c;
    }
    return s;
}

std::string modifier_str(uint64_t m) {
    if (m == KMSCAP_MOD_LINEAR) return "LINEAR";
    if (m == KMSCAP_MOD_INVALID) return "implicit";
    char b[32];
    std::snprintf(b, sizeof(b), "0x%016llx", static_cast<unsigned long long>(m));
    return b;
}

// "renderD129 (226:129)" for a device number from BUFFERS.
std::string device_str(uint64_t dev) {
    if (!dev) return "none (CPU path)";
    const unsigned maj = major(static_cast<dev_t>(dev)), min = minor(static_cast<dev_t>(dev));
    std::error_code ec;
    const fs::path target = fs::read_symlink("/sys/dev/char/" + std::to_string(maj) + ":" + std::to_string(min), ec);
    std::string name = ec ? std::string("?") : target.filename().string();
    return name + " (" + std::to_string(maj) + ":" + std::to_string(min) + ")";
}

template <size_t N>
std::string fixed(const char (&s)[N]) {
    return std::string(s, strnlen(s, N));
}

struct Args {
    std::string socket;
    std::string monitor;
    bool list = false;
    double seconds = 3.0;
    uint32_t transport = KMSCAP_TRANSPORT_AUTO;
    uint32_t buffers = 0;
    uint32_t flags = 0;
    uint32_t max_fps = 0;
    int quality = kKalleSyncQuality;
    fs::path out_dir = ".";
    bool quiet = false;
    bool verify = false;
    int hold_ms = 0;
};

void usage() {
    std::printf(
        "Usage: kmscap-client [options]\n"
        "  --socket PATH        server socket (default $XDG_RUNTIME_DIR/" KMSCAP_SOCKET_NAME ")\n"
        "  --list               list the server's monitors and exit\n"
        "  --monitor NAME       monitor to capture, e.g. HDMI-A-1 or card1:DP-2 (default: server's choice)\n"
        "  --seconds N          how long to receive (default 3)\n"
        "  --transport T        auto | dmabuf | shm (default auto; falls back to shm if DMA-BUFs\n"
        "                       cannot be mapped)\n"
        "  --buffers N          buffers to ask for, %d-%d (default %d)\n"
        "  --every-vblank       ask for a frame every refresh, even when nothing changed\n"
        "  --no-cursor          ask for frames without the cursor\n"
        "  --max-fps N          ask the server to cap the frame rate\n"
        "  --quality Q          JPEG quality (default %d, as KalleSync)\n"
        "  --out-dir DIR        where to write the frame files (default .)\n"
        "  --verify-test-pattern  check the colours of the server's --test-pattern, and that every\n"
        "                       vblank was delivered or reported as dropped/missed; exit 1 if not\n"
        "  --hold-ms N          keep each buffer N ms before releasing it (simulates a slow consumer)\n"
        "  --quiet              summary only\n",
        KMSCAP_MIN_BUFFERS, KMSCAP_MAX_BUFFERS, KMSCAP_DEFAULT_BUFFERS, kKalleSyncQuality);
}

bool parse(int argc, char** argv, Args& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "error: %s needs a value\n", arg.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--socket") a.socket = value();
        else if (arg == "--list") a.list = true;
        else if (arg == "--monitor") a.monitor = value();
        else if (arg == "--seconds") a.seconds = std::atof(value().c_str());
        else if (arg == "--transport") {
            const std::string t = value();
            if (t == "auto") a.transport = KMSCAP_TRANSPORT_AUTO;
            else if (t == "dmabuf") a.transport = KMSCAP_TRANSPORT_DMABUF;
            else if (t == "shm") a.transport = KMSCAP_TRANSPORT_SHM;
            else {
                std::fprintf(stderr, "error: --transport takes auto, dmabuf or shm\n");
                return false;
            }
        } else if (arg == "--buffers") a.buffers = static_cast<uint32_t>(std::atoi(value().c_str()));
        else if (arg == "--every-vblank") a.flags |= KMSCAP_START_EVERY_VBLANK;
        else if (arg == "--no-cursor") a.flags |= KMSCAP_START_NO_CURSOR;
        else if (arg == "--max-fps") a.max_fps = static_cast<uint32_t>(std::atoi(value().c_str()));
        else if (arg == "--quality") a.quality = std::atoi(value().c_str());
        else if (arg == "--out-dir") a.out_dir = value();
        else if (arg == "--verify-test-pattern") a.verify = true;
        else if (arg == "--quiet") a.quiet = true;
        else if (arg == "--hold-ms") a.hold_ms = std::atoi(value().c_str());
        else if (arg == "-h" || arg == "--help") {
            usage();
            std::exit(0);
        } else {
            std::fprintf(stderr, "error: unknown option %s (see --help)\n", arg.c_str());
            return false;
        }
    }
    if (a.seconds <= 0 || a.quality < 1 || a.quality > 100) {
        std::fprintf(stderr, "error: --seconds must be > 0 and --quality 1-100\n");
        return false;
    }
    if (a.socket.empty()) {
        const char* rd = std::getenv("XDG_RUNTIME_DIR");
        a.socket = rd && *rd ? std::string(rd) + "/" KMSCAP_SOCKET_NAME : "/run/kmscap/" KMSCAP_SOCKET_NAME;
    }
    return true;
}

// ---- receiving -------------------------------------------------------------------------------

struct Msg {
    std::vector<unsigned char> data;
    std::vector<int> fds;
    int64_t recv_ns = 0;  // stamped the moment the packet was read
};

// Reads the socket on its own thread so receive times are not delayed by JPEG encoding.
class Receiver {
public:
    explicit Receiver(int sock) : sock_(sock), thread_([this] { run(); }) {}
    ~Receiver() {
        quit_ = true;
        thread_.join();
        for (auto& m : q_)
            for (int fd : m.fds) close(fd);
    }
    // Waits up to timeout_ms for a message. Returns false on timeout or when the socket closed.
    bool pop(Msg& out, int timeout_ms) {
        std::unique_lock<std::mutex> l(mu_);
        cv_.wait_for(l, std::chrono::milliseconds(timeout_ms), [&] { return !q_.empty() || closed_; });
        if (q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        return true;
    }
    bool closed() {
        std::lock_guard<std::mutex> l(mu_);
        return closed_ && q_.empty();
    }

private:
    void run() {
        while (!quit_) {
            pollfd p{sock_, POLLIN, 0};
            if (poll(&p, 1, 100) <= 0) continue;
            Msg m;
            m.data.resize(sizeof(kmscap_monitor_list) + 64);
            int fds[KMSCAP_MAX_BUFFERS];
            int nfds = 0;
            const ssize_t n = kmscap_recv(sock_, m.data.data(), m.data.size(), fds, KMSCAP_MAX_BUFFERS, &nfds, 0);
            m.recv_ns = now_ns();
            if (n <= 0) {
                if (n == -EAGAIN || n == -EINTR) continue;
                std::lock_guard<std::mutex> l(mu_);
                closed_ = true;
                cv_.notify_all();
                return;
            }
            m.data.resize(static_cast<size_t>(n));
            m.fds.assign(fds, fds + nfds);
            std::lock_guard<std::mutex> l(mu_);
            q_.push_back(std::move(m));
            cv_.notify_all();
        }
    }

    int sock_;
    std::atomic<bool> quit_{false};
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Msg> q_;
    bool closed_ = false;
    std::thread thread_;
};

const kmscap_header* header(const Msg& m) {
    return m.data.size() >= sizeof(kmscap_header) ? reinterpret_cast<const kmscap_header*>(m.data.data()) : nullptr;
}

bool send_simple(int sock, uint16_t type) {
    kmscap_header h{};
    kmscap_init_header(&h, type, sizeof(h));
    return kmscap_send(sock, &h, sizeof(h), nullptr, 0) == 0;
}

// Waits for a reply of one type; ERROR replies are printed and end the wait.
bool wait_for(Receiver& rx, uint16_t type, size_t size, Msg& out, int timeout_ms = 5000) {
    const int64_t until = now_ns() + static_cast<int64_t>(timeout_ms) * 1000000;
    while (now_ns() < until) {
        Msg m;
        if (!rx.pop(m, 100)) {
            if (rx.closed()) break;
            continue;
        }
        const kmscap_header* h = header(m);
        if (!h) continue;
        if (h->type == KMSCAP_MSG_ERROR && m.data.size() == sizeof(kmscap_error)) {
            const auto* e = reinterpret_cast<const kmscap_error*>(m.data.data());
            std::fprintf(stderr, "server error %u: %s\n", e->code, fixed(e->message).c_str());
            return false;
        }
        if (kmscap_check(m.data.data(), static_cast<ssize_t>(m.data.size()), type, size)) {
            out = std::move(m);
            return true;
        }
        for (int fd : m.fds) close(fd);
    }
    std::fprintf(stderr, "error: no reply from the server (or it closed the connection)\n");
    return false;
}

// ---- buffers ---------------------------------------------------------------------------------

struct Mapping {
    int fd = -1;
    void* addr = nullptr;
    size_t size = 0;
};

struct BufferSet {
    kmscap_buffers info{};
    std::vector<Mapping> maps;
    void clear() {
        for (auto& m : maps) {
            if (m.addr) munmap(m.addr, m.size);
            if (m.fd >= 0) close(m.fd);
        }
        maps.clear();
    }
};

// ---- output files ----------------------------------------------------------------------------

bool write_file(const fs::path& p, const unsigned char* d, size_t n) {
    std::ofstream o(p, std::ios::binary);
    o.write(reinterpret_cast<const char*>(d), static_cast<std::streamsize>(n));
    return static_cast<bool>(o);
}

// Decodes like windows/udpViewPort.cpp (TJPF_BGRX) -> R,G,B,X bytes.
bool decode_like_windows(const CompressedFrame& net, std::vector<unsigned char>& rgbx) {
    rgbx.resize(static_cast<size_t>(net.width) * static_cast<size_t>(net.height) * 4);
    tjhandle dec = tjInitDecompress();
    if (!dec) return false;
    const int r = tjDecompress2(dec, net.data.data(), static_cast<unsigned long>(net.data.size()), rgbx.data(),
                                net.width, 0, net.height, TJPF_BGRX, TJFLAG_FASTDCT);
    tjDestroy(dec);
    return r == 0;
}

bool write_viewer_jpeg(const fs::path& path, const CompressedFrame& net) {
    std::vector<unsigned char> rgbx;
    if (!decode_like_windows(net, rgbx)) return false;
    tjhandle enc = tjInitCompress();
    if (!enc) return false;
    unsigned char* jpeg = nullptr;
    unsigned long size = 0;
    const int e = tjCompress2(enc, rgbx.data(), net.width, 0, net.height, TJPF_RGBX, &jpeg, &size, TJSAMP_420, 92, 0);
    tjDestroy(enc);
    const bool ok = e == 0 && write_file(path, jpeg, size);
    tjFree(jpeg);
    return ok;
}

bool write_ppm(const fs::path& path, const std::vector<unsigned char>& bgrx, int w, int h) {
    std::ofstream o(path, std::ios::binary);
    o << "P6\n" << w << " " << h << "\n255\n";
    std::vector<unsigned char> row(static_cast<size_t>(w) * 3);
    for (int y = 0; y < h; ++y) {
        const unsigned char* s = bgrx.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
        for (int x = 0; x < w; ++x) {
            row[static_cast<size_t>(x) * 3] = s[x * 4 + 2];
            row[static_cast<size_t>(x) * 3 + 1] = s[x * 4 + 1];
            row[static_cast<size_t>(x) * 3 + 2] = s[x * 4];
        }
        o.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return static_cast<bool>(o);
}

// ---- test pattern check (pattern documented in PROTOCOL.md) ---------------------------------

struct Rgb {
    int r, g, b;
};
const Rgb kBars[8] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
                      {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0}};
const Rgb kCursor = {255, 128, 0};

bool near(const Rgb& got, const Rgb& want, int tol) {
    return std::abs(got.r - want.r) <= tol && std::abs(got.g - want.g) <= tol && std::abs(got.b - want.b) <= tol;
}

// Checks one frame. bytes: 0 = B,G,R,X (raw capture), 1 = R,G,B,X (decoded like Windows).
int check_pattern(const unsigned char* px, int w, int h, bool rgb_order, int tol, const kmscap_frame& f, bool cursor,
                  std::string& why) {
    auto at = [&](int x, int y) {
        const unsigned char* p = px + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
        return rgb_order ? Rgb{p[0], p[1], p[2]} : Rgb{p[2], p[1], p[0]};
    };
    int bad = 0;
    for (int i = 0; i < 8; ++i) {
        const int x = (2 * i + 1) * w / 16, y = 3 * h / 8;
        const Rgb got = at(x, y);
        if (!near(got, kBars[i], tol)) {
            ++bad;
            char b[160];
            std::snprintf(b, sizeof(b), " bar %d at %d,%d is %d,%d,%d want %d,%d,%d;", i, x, y, got.r, got.g, got.b,
                          kBars[i].r, kBars[i].g, kBars[i].b);
            why += b;
        }
    }
    if (cursor) {
        if (!(f.flags & KMSCAP_FRAME_CURSOR_VISIBLE)) {
            ++bad;
            why += " cursor flag missing;";
        } else {
            const int x = f.cursor_x + 16, y = f.cursor_y + 16;
            if (x >= 0 && y >= 0 && x < w && y < h) {
                const Rgb got = at(x, y);
                if (!near(got, kCursor, tol)) {
                    ++bad;
                    char b[120];
                    std::snprintf(b, sizeof(b), " cursor at %d,%d is %d,%d,%d want 255,128,0;", x, y, got.r, got.g, got.b);
                    why += b;
                }
            }
        }
    }
    return bad;
}

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    const size_t i = static_cast<size_t>(std::min<double>(static_cast<double>(v.size() - 1), std::round(p * static_cast<double>(v.size() - 1))));
    return v[i];
}
double mean(const std::vector<double>& v) {
    double s = 0;
    for (double x : v) s += x;
    return v.empty() ? 0 : s / static_cast<double>(v.size());
}

const char* transport_name(uint32_t t) {
    return t == KMSCAP_TRANSPORT_DMABUF ? "DMA-BUF" : t == KMSCAP_TRANSPORT_SHM ? "shared memory" : "auto";
}

}  // namespace

int main(int argc, char** argv) {
    Args args;
    if (!parse(argc, argv, args)) return 2;

    int sock = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (args.socket.size() >= sizeof(addr.sun_path)) {
        std::fprintf(stderr, "error: socket path too long\n");
        return 1;
    }
    std::memcpy(addr.sun_path, args.socket.c_str(), args.socket.size() + 1);
    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::fprintf(stderr, "error: cannot connect to %s: %s (is kmscap running?)\n", args.socket.c_str(),
                     std::strerror(errno));
        return 1;
    }
    Receiver rx(sock);

    kmscap_hello hello{};
    kmscap_init_header(&hello.h, KMSCAP_MSG_HELLO, sizeof(hello));
    hello.client_version = KMSCAP_PROTOCOL_VERSION;
    kmscap_send(sock, &hello, sizeof(hello), nullptr, 0);
    Msg reply;
    if (!wait_for(rx, KMSCAP_MSG_HELLO_REPLY, sizeof(kmscap_hello_reply), reply)) return 1;
    const auto* hr = reinterpret_cast<const kmscap_hello_reply*>(reply.data.data());
    std::printf("server: %s, protocol %u\n", fixed(hr->server_name).c_str(), hr->server_version);

    if (args.list) {
        send_simple(sock, KMSCAP_MSG_LIST_MONITORS);
        if (!wait_for(rx, KMSCAP_MSG_MONITOR_LIST, sizeof(kmscap_monitor_list), reply)) return 1;
        const auto* l = reinterpret_cast<const kmscap_monitor_list*>(reply.data.data());
        std::printf("%-10s %-11s %-12s %-12s %-10s %-9s %s\n", "card", "driver", "name", "status", "mode", "refresh",
                    "monitor");
        for (uint32_t i = 0; i < l->count && i < KMSCAP_MAX_MONITORS; ++i) {
            const auto& m = l->monitors[i];
            char mode[32] = "-", rate[32] = "-";
            if (m.flags & KMSCAP_MONITOR_ACTIVE) {
                std::snprintf(mode, sizeof(mode), "%ux%u", m.width, m.height);
                std::snprintf(rate, sizeof(rate), "%.3f", m.refresh_mhz / 1000.0);
            }
            std::printf("%-10s %-11s %-12s %-12s %-10s %-9s %s%s%s\n", fixed(m.card).c_str(), fixed(m.driver).c_str(),
                        fixed(m.name).c_str(),
                        (m.flags & KMSCAP_MONITOR_ACTIVE) ? "active" : (m.flags & KMSCAP_MONITOR_CONNECTED) ? "connected" : "-",
                        mode, rate, fixed(m.description).c_str(), (m.flags & KMSCAP_MONITOR_HDR) ? " [HDR]" : "",
                        (m.flags & KMSCAP_MONITOR_DEFAULT) ? " [default]" : "");
        }
        return 0;
    }

    std::error_code ec;
    fs::create_directories(args.out_dir, ec);
    if (ec) {
        std::fprintf(stderr, "error: cannot create %s: %s\n", args.out_dir.c_str(), ec.message().c_str());
        return 1;
    }

    uint32_t transport = args.transport;
    BufferSet bufs;
    std::string monitor_name;
    uint32_t transport_used = 0;

    // Per-frame results.
    std::vector<double> latency_ms, capture_ms, transit_ms, copy_ms, encode_ms;
    std::vector<size_t> jpeg_sizes;
    uint64_t frames = 0, repeats = 0, missed = 0, dropped = 0, generations = 0;
    int64_t first_vblank = 0, last_vblank = 0;
    std::vector<unsigned char> tight, last_tight;
    CompressedFrame last_jpeg;
    kmscap_frame last_frame{};
    int last_w = 0, last_h = 0;
    int verify_failures = 0, verify_checked = 0;
    std::string verify_why;
    // Frame accounting for the test pattern, which shows a new picture at every vblank: after
    // the first FRAME, every vblank must come back as a FRAME, a dropped or a missed count.
    struct {
        uint64_t frames = 0, first_seq = 0, last_seq = 0, dropped = 0, missed = 0;
        bool synthetic = false;
    } acct;
    bool stopped = false;
    int64_t end_ns = 0;

    auto start_stream = [&](uint32_t t) -> bool {
        kmscap_start st{};
        kmscap_init_header(&st.h, KMSCAP_MSG_START, sizeof(st));
        std::snprintf(st.monitor, sizeof(st.monitor), "%s", args.monitor.c_str());
        st.transport = t;
        st.buffer_count = args.buffers;
        st.flags = args.flags;
        st.max_fps = args.max_fps;
        kmscap_send(sock, &st, sizeof(st), nullptr, 0);
        Msg m;
        if (!wait_for(rx, KMSCAP_MSG_STARTED, sizeof(kmscap_started), m)) return false;
        const auto* s = reinterpret_cast<const kmscap_started*>(m.data.data());
        monitor_name = fixed(s->monitor);
        transport_used = s->transport;
        std::printf("started: monitor %s, %s, %u buffers\n", monitor_name.c_str(), transport_name(s->transport),
                    s->buffer_count);
        return true;
    };
    auto stop_stream = [&]() {
        send_simple(sock, KMSCAP_MSG_STOP);
        // Release anything still queued, until STOPPED.
        const int64_t until = now_ns() + 2'000'000'000LL;
        while (now_ns() < until) {
            Msg m;
            if (!rx.pop(m, 100)) {
                if (rx.closed()) break;
                continue;
            }
            for (int fd : m.fds) close(fd);
            const kmscap_header* h = header(m);
            if (h && h->type == KMSCAP_MSG_STOPPED) break;
        }
        bufs.clear();
    };

    if (!start_stream(transport)) return 1;
    std::printf("receiving for %.1f s ...\n\n", args.seconds);
    end_ns = now_ns() + static_cast<int64_t>(args.seconds * 1e9);

    while (!stopped && now_ns() < end_ns) {
        Msg m;
        if (!rx.pop(m, 100)) {
            if (rx.closed()) {
                std::fprintf(stderr, "error: server closed the connection\n");
                return 1;
            }
            continue;
        }
        const kmscap_header* h = header(m);
        if (!h || h->magic != KMSCAP_MAGIC) {
            for (int fd : m.fds) close(fd);
            continue;
        }

        switch (h->type) {
            case KMSCAP_MSG_BUFFERS: {
                if (!kmscap_check(m.data.data(), static_cast<ssize_t>(m.data.size()), KMSCAP_MSG_BUFFERS, sizeof(kmscap_buffers))) break;
                bufs.clear();
                std::memcpy(&bufs.info, m.data.data(), sizeof(bufs.info));
                const auto& b = bufs.info;
                ++generations;
                bool ok = b.fourcc == KMSCAP_FOURCC_XRGB8888 && m.fds.size() == b.count &&
                          b.modifier == KMSCAP_MOD_LINEAR && b.stride >= b.width * 4;
                for (size_t i = 0; i < m.fds.size(); ++i) {
                    Mapping mp;
                    mp.fd = m.fds[i];
                    mp.size = static_cast<size_t>(b.size);
                    void* a = mmap(nullptr, mp.size, PROT_READ, MAP_SHARED, mp.fd, 0);
                    if (a == MAP_FAILED) {
                        std::fprintf(stderr, "cannot mmap %s buffer %zu: %s\n", transport_name(b.transport), i,
                                     std::strerror(errno));
                        ok = false;
                    } else {
                        mp.addr = a;
                    }
                    bufs.maps.push_back(mp);
                }
                m.fds.clear();
                std::printf("buffers: generation %u, %ux%u, %s, stride %u, modifier %s, %u x %s, source %s %s%s%s\n",
                            b.generation, b.width, b.height, fourcc_str(b.fourcc).c_str(), b.stride,
                            modifier_str(b.modifier).c_str(), b.count, transport_name(b.transport),
                            fourcc_str(b.source_fourcc).c_str(), modifier_str(b.source_modifier).c_str(),
                            (b.flags & KMSCAP_BUFFERS_CPU_PATH) ? ", CPU path" : "",
                            (b.flags & KMSCAP_BUFFERS_SYNTHETIC) ? ", test pattern" : "");
                if (!args.quiet && ok) {
                    std::printf("%6s %10s %7s %9s %9s %9s %8s %8s %9s %6s %5s\n", "frame", "size", "vblank", "latency",
                                "capture", "transit", "copy", "encode", "jpeg(KB)", "pkts", "flags");
                }
                if (!ok && b.transport == KMSCAP_TRANSPORT_DMABUF && args.transport != KMSCAP_TRANSPORT_SHM) {
                    // Some drivers (NVIDIA) do not allow CPU mapping of DMA-BUFs: use shared memory.
                    std::printf("DMA-BUFs are not CPU-readable here; restarting with shared memory\n");
                    stop_stream();
                    transport = KMSCAP_TRANSPORT_SHM;
                    if (!start_stream(transport)) return 1;
                    break;
                }
                if (!ok) {
                    std::fprintf(stderr, "error: cannot use these buffers\n");
                    return 1;
                }
                break;
            }
            case KMSCAP_MSG_FRAME: {
                if (!kmscap_check(m.data.data(), static_cast<ssize_t>(m.data.size()), KMSCAP_MSG_FRAME, sizeof(kmscap_frame))) break;
                kmscap_frame f;
                std::memcpy(&f, m.data.data(), sizeof(f));
                kmscap_release rel{};
                kmscap_init_header(&rel.h, KMSCAP_MSG_RELEASE, sizeof(rel));
                rel.generation = f.generation;
                rel.buffer = f.buffer;
                if (f.frame_seq == 0) acct = {};  // a (re)started stream
                if (acct.frames++ == 0) {
                    acct.first_seq = f.vblank_seq;
                } else {
                    if (f.vblank_seq <= acct.last_seq) {
                        ++verify_failures;  // a duplicate or out-of-order frame
                        if (verify_why.empty()) verify_why = "vblank " + std::to_string(f.vblank_seq) + " sent twice";
                    }
                    acct.dropped += f.dropped_frames;
                    acct.missed += f.missed_vblanks;
                }
                acct.last_seq = f.vblank_seq;
                acct.synthetic = (bufs.info.flags & KMSCAP_BUFFERS_SYNTHETIC) != 0;
                if (f.generation != bufs.info.generation || f.buffer >= bufs.maps.size() || !bufs.maps[f.buffer].addr) {
                    kmscap_send(sock, &rel, sizeof(rel), nullptr, 0);
                    break;
                }
                const auto& b = bufs.info;
                const int w = static_cast<int>(b.width), hgt = static_cast<int>(b.height);

                // Copy out to the KalleSync layout (stride = width*4), then give the buffer back.
                const int64_t c0 = now_ns();
                const Mapping& mp = bufs.maps[f.buffer];
                dma_buf_sync sync{};
                if (b.transport == KMSCAP_TRANSPORT_DMABUF) {
                    sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
                    ioctl(mp.fd, DMA_BUF_IOCTL_SYNC, &sync);
                }
                tight.resize(static_cast<size_t>(w) * static_cast<size_t>(hgt) * 4);
                const auto* src = static_cast<const unsigned char*>(mp.addr) + b.offset;
                if (b.stride == b.width * 4) {
                    std::memcpy(tight.data(), src, tight.size());
                } else {
                    for (int y = 0; y < hgt; ++y)
                        std::memcpy(tight.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4,
                                    src + static_cast<size_t>(y) * b.stride, static_cast<size_t>(w) * 4);
                }
                if (b.transport == KMSCAP_TRANSPORT_DMABUF) {
                    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
                    ioctl(mp.fd, DMA_BUF_IOCTL_SYNC, &sync);
                }
                if (args.hold_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(args.hold_ms));
                kmscap_send(sock, &rel, sizeof(rel), nullptr, 0);
                const int64_t c1 = now_ns();

                // Exactly KalleSync's encoding step (linux/capture.cpp).
                CompressedFrame jpeg = compress_frame(tight.data(), w, hgt, kNetworkPixelFormat, args.quality);
                const int64_t c2 = now_ns();
                if (jpeg.data.empty()) {
                    std::fprintf(stderr, "error: compress_frame failed\n");
                    return 1;
                }

                const int64_t lat = m.recv_ns - f.vblank_ns;
                latency_ms.push_back(ms(lat));
                capture_ms.push_back(ms(f.ready_ns - f.vblank_ns));
                transit_ms.push_back(ms(m.recv_ns - f.ready_ns));
                copy_ms.push_back(ms(c1 - c0));
                encode_ms.push_back(ms(c2 - c1));
                jpeg_sizes.push_back(jpeg.data.size());
                const size_t packets = (jpeg.data.size() + kCryptoOverhead + kChunkPayload - 1) / kChunkPayload + 1;
                if (frames == 0) first_vblank = f.vblank_ns;
                last_vblank = f.vblank_ns;
                ++frames;
                repeats += (f.flags & KMSCAP_FRAME_REPEAT) ? 1 : 0;
                missed += f.missed_vblanks;
                dropped += f.dropped_frames;

                if (args.verify && (b.flags & KMSCAP_BUFFERS_SYNTHETIC)) {
                    const bool cur = !(args.flags & KMSCAP_START_NO_CURSOR);
                    std::string why;
                    // Raw pixels: exact apart from rounding (GPU sampling of 10-bit sources).
                    int bad = check_pattern(tight.data(), w, hgt, false, 2, f, cur, why);
                    // After the network JPEG, decoded like the Windows viewer.
                    std::vector<unsigned char> rgbx;
                    if (decode_like_windows(jpeg, rgbx)) bad += check_pattern(rgbx.data(), w, hgt, true, 20, f, cur, why);
                    else ++bad;
                    ++verify_checked;
                    if (bad) {
                        ++verify_failures;
                        if (verify_why.empty()) verify_why = "frame " + std::to_string(f.frame_seq) + ":" + why;
                    }
                }

                if (!args.quiet) {
                    char size[24], fl[8] = "";
                    std::snprintf(size, sizeof(size), "%dx%d", w, hgt);
                    if (f.flags & KMSCAP_FRAME_CURSOR_VISIBLE) std::strcat(fl, "C");
                    if (f.flags & KMSCAP_FRAME_REPEAT) std::strcat(fl, "R");
                    if (f.flags & KMSCAP_FRAME_TIMER_TIMING) std::strcat(fl, "T");
                    if (f.missed_vblanks) std::strcat(fl, "M");
                    if (f.dropped_frames) std::strcat(fl, "D");
                    std::printf("%6llu %10s %7llu %8.2fms %7.2fms %7.2fms %6.2fms %6.2fms %9.1f %6zu %5s\n",
                                static_cast<unsigned long long>(f.frame_seq), size,
                                static_cast<unsigned long long>(f.vblank_seq % 10000000), ms(lat),
                                ms(f.ready_ns - f.vblank_ns), ms(m.recv_ns - f.ready_ns), ms(c1 - c0), ms(c2 - c1),
                                static_cast<double>(jpeg.data.size()) / 1024.0, packets, fl);
                }
                last_tight.swap(tight);
                last_jpeg = std::move(jpeg);
                last_frame = f;
                last_w = w;
                last_h = hgt;
                break;
            }
            case KMSCAP_MSG_EVENT: {
                if (m.data.size() != sizeof(kmscap_event)) break;
                const auto* e = reinterpret_cast<const kmscap_event*>(m.data.data());
                static const char* names[] = {"?", "monitor lost", "monitor restored", "format changed", "warning"};
                std::printf("event: %s (%s): %s\n", e->code < 5 ? names[e->code] : "?", fixed(e->monitor).c_str(),
                            fixed(e->message).c_str());
                break;
            }
            case KMSCAP_MSG_ERROR: {
                if (m.data.size() != sizeof(kmscap_error)) break;
                const auto* e = reinterpret_cast<const kmscap_error*>(m.data.data());
                std::fprintf(stderr, "server error %u: %s\n", e->code, fixed(e->message).c_str());
                break;
            }
            case KMSCAP_MSG_STOPPED:
                std::printf("server stopped the stream\n");
                stopped = true;
                break;
            default:
                break;
        }
        for (int fd : m.fds) close(fd);
    }
    if (!stopped) stop_stream();
    close(sock);

    std::printf("\n");
    if (frames == 0) {
        std::fprintf(stderr,
                     "error: no frames. kmscap only sends a frame when the screen changes: move the mouse,\n"
                     "or use --every-vblank. Check the server log for errors.\n");
        return 1;
    }

    const double span_s = static_cast<double>(last_vblank - first_vblank) / 1e9;
    const double fps = span_s > 0 ? static_cast<double>(frames - 1) / span_s : 0.0;
    const auto& b = bufs.info;
    size_t jpeg_total = 0;
    for (size_t s : jpeg_sizes) jpeg_total += s;
    const double jpeg_avg = static_cast<double>(jpeg_total) / static_cast<double>(frames);

    std::printf("monitor     %s, %dx%d @ %.3f Hz\n", monitor_name.c_str(), last_w, last_h, b.refresh_mhz / 1000.0);
    std::printf("source      %s, modifier %s%s\n", fourcc_str(b.source_fourcc).c_str(), modifier_str(b.source_modifier).c_str(),
                (b.flags & KMSCAP_BUFFERS_SOURCE_HDR) ? ", HDR (not tone-mapped)" : "");
    std::printf("transport   %s, %u buffers, %s (bytes B,G,R,X), stride %u%s\n", transport_name(transport_used), b.count,
                fourcc_str(b.fourcc).c_str(), b.stride, generations > 1 ? ", buffers re-sent on a size change" : "");
    std::printf("gpu         %s\n", device_str(b.device).c_str());
    std::printf("frames      %llu in %.2f s = %.2f fps (from vblank timestamps); %llu repeats, %llu missed vblanks, "
                "%llu dropped by the server\n",
                static_cast<unsigned long long>(frames), span_s, fps, static_cast<unsigned long long>(repeats),
                static_cast<unsigned long long>(missed), static_cast<unsigned long long>(dropped));
    std::printf("latency     vblank -> client: avg %.2f, p50 %.2f, p95 %.2f, max %.2f ms\n", mean(latency_ms),
                percentile(latency_ms, 0.5), percentile(latency_ms, 0.95), percentile(latency_ms, 1.0));
    std::printf("            of which capture (vblank -> pixels ready): avg %.2f, p95 %.2f ms; socket: avg %.3f ms\n",
                mean(capture_ms), percentile(capture_ms, 0.95), mean(transit_ms));
    std::printf("client      copy-out avg %.2f ms, JPEG encode avg %.2f ms (p95 %.2f)\n", mean(copy_ms), mean(encode_ms),
                percentile(encode_ms, 0.95));
    std::printf("network     KalleSync payload: CompressedFrame{width=%d height=%d pixel_format=%d (TJPF_RGBX)}, JPEG "
                "4:2:0 q=%d, avg %.1f KB = %zu UDP packets/frame (1400-byte chunks + metadata)\n",
                last_jpeg.width, last_jpeg.height, last_jpeg.pixel_format, args.quality, jpeg_avg / 1024.0,
                static_cast<size_t>((jpeg_avg + kCryptoOverhead + kChunkPayload - 1) / kChunkPayload) + 1);

    const fs::path net = args.out_dir / "frame_network.jpg";
    const fs::path view = args.out_dir / "frame_viewer.jpg";
    const fs::path raw = args.out_dir / "frame_lossless.ppm";
    if (!write_file(net, last_jpeg.data.data(), last_jpeg.data.size()) || !write_viewer_jpeg(view, last_jpeg) ||
        !write_ppm(raw, last_tight, last_w, last_h)) {
        std::fprintf(stderr, "error: cannot write frame files to %s\n", args.out_dir.c_str());
        return 1;
    }
    std::printf("wrote       %s (exact network payload; red/blue look swapped in a normal viewer)\n", net.c_str());
    std::printf("            %s (decoded the way Windows does; colours should look right)\n", view.c_str());
    std::printf("            %s (raw pixels before JPEG)\n", raw.c_str());

    if (args.verify) {
        if (verify_checked == 0) {
            std::printf("verify      FAILED: no test-pattern frames (start the server with --test-pattern)\n");
            return 1;
        }
        if (verify_failures) {
            std::printf("verify      FAILED: %d of %d frames wrong. First: %s\n", verify_failures, verify_checked,
                        verify_why.c_str());
            return 1;
        }
        std::printf("verify      ok: bars and cursor correct in all %d frames, raw and after the network JPEG\n",
                    verify_checked);
        if (acct.synthetic && args.max_fps == 0 && !(args.flags & KMSCAP_START_EVERY_VBLANK)) {
            const uint64_t vblanks = acct.last_seq - acct.first_seq;
            const uint64_t accounted = (acct.frames - 1) + acct.dropped + acct.missed;
            if (vblanks != accounted) {
                std::printf("verify      FAILED accounting: %llu vblanks after the first frame, but %llu frames + %llu "
                            "dropped + %llu missed\n",
                            static_cast<unsigned long long>(vblanks), static_cast<unsigned long long>(acct.frames - 1),
                            static_cast<unsigned long long>(acct.dropped), static_cast<unsigned long long>(acct.missed));
                return 1;
            }
            std::printf("verify      accounting ok: %llu vblanks = %llu frames + %llu dropped + %llu missed, no duplicates\n",
                        static_cast<unsigned long long>(vblanks), static_cast<unsigned long long>(acct.frames - 1),
                        static_cast<unsigned long long>(acct.dropped), static_cast<unsigned long long>(acct.missed));
        }
    }
    return 0;
}
