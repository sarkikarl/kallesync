// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
//
// kmscapture: see kmscapture.h.
//
// The protocol is described in linux/kmscap/PROTOCOL.md. This follows the reference client,
// linux/kmscap/client/kmscap_client.cpp (MIT): its connect, receive and copy-out path, without
// the statistics, test-pattern checks and file writing. It includes only the MIT protocol
// headers from linux/kmscap/protocol (linux/CMakeLists.txt adds only that folder).

#include "kmscapture.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

#include <linux/dma-buf.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "kmscap_ipc.h"
#include "kmscap_protocol.h"

namespace kmscapture {
namespace {

constexpr int kReplyTimeoutMs = 5000;   // HELLO_REPLY, STARTED, first BUFFERS
constexpr uint32_t kMaxSide = 16384;    // sanity limit for frame width and height

int64_t now_ms() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

template <size_t N>
std::string fixed(const char (&s)[N]) {
    return std::string(s, strnlen(s, N));
}

const char* transport_name(uint32_t t) {
    return t == KMSCAP_TRANSPORT_DMABUF ? "DMA-BUF" : t == KMSCAP_TRANSPORT_SHM ? "shared memory" : "auto";
}

// One received packet and the fds that came with it.
struct Msg {
    std::vector<unsigned char> data;
    int fds[KMSCAP_MAX_BUFFERS];
    int nfds = 0;

    const kmscap_header* header() const {
        return data.size() >= sizeof(kmscap_header) ? reinterpret_cast<const kmscap_header*>(data.data()) : nullptr;
    }
    bool is(uint16_t type, size_t size) const {
        return kmscap_check(data.data(), static_cast<ssize_t>(data.size()), type, size) != 0;
    }
    void close_fds() {
        for (int i = 0; i < nfds; ++i) close(fds[i]);
        nfds = 0;
    }
};

struct Mapping {
    int fd = -1;
    void* addr = nullptr;
    size_t size = 0;
};

struct State {
    int sock = -1;
    Options opt;
    uint32_t transport = KMSCAP_TRANSPORT_AUTO;  // what START asked for

    kmscap_buffers bufs{};       // the current buffer generation
    bool have_bufs = false;
    std::vector<Mapping> maps;   // one per buffer of that generation
    bool monitor_off = false;

    kmscap_frame pending{};      // newest FRAME received but not copied out yet
    bool have_pending = false;

    std::vector<unsigned char> picture;  // last picture copied out: B,G,R,X, stride width*4
    bool have_picture = false;
    int width = 0, height = 0;
    uint64_t seq = 0;
    bool cursor = false;

    std::string error;
    std::string last_logged;
};

State g;

// Logs a line, but not the same line twice in a row (a capture loop retrying a dead stream).
void log(const std::string& s) {
    if (s == g.last_logged) return;
    g.last_logged = s;
    std::printf("kmscapture: %s\n", s.c_str());
}

Status fail(Status s, const std::string& why) {
    g.error = why;
    log(why);
    return s;
}

void unmap_all() {
    for (Mapping& m : g.maps) {
        if (m.addr) munmap(m.addr, m.size);
        if (m.fd >= 0) close(m.fd);
    }
    g.maps.clear();
    g.have_bufs = false;
}

// Closing the socket ends the stream and gives every buffer back.
void disconnect() {
    g.have_pending = false;
    unmap_all();
    if (g.sock >= 0) close(g.sock);
    g.sock = -1;
}

void send_release(uint32_t generation, uint32_t buffer) {
    kmscap_release rel{};
    kmscap_init_header(&rel.h, KMSCAP_MSG_RELEASE, sizeof(rel));
    rel.generation = generation;
    rel.buffer = buffer;
    kmscap_send(g.sock, &rel, sizeof(rel), nullptr, 0);
}

// Gives back a picture that was never copied out, because a newer one replaced it.
void drop_pending() {
    if (!g.have_pending) return;
    send_release(g.pending.generation, g.pending.buffer);
    g.have_pending = false;
}

// Reads one packet. Returns 1 for a message, 0 if none came within timeout_ms, or -errno when
// the connection is gone.
int recv_msg(int sock, Msg& m, int timeout_ms) {
    pollfd p{sock, POLLIN, 0};
    int r;
    do {
        r = poll(&p, 1, timeout_ms);
    } while (r < 0 && errno == EINTR);
    if (r < 0) return -errno;
    if (r == 0) return 0;

    m.data.resize(sizeof(kmscap_monitor_list) + 64);  // the largest message, with room to spare
    const ssize_t n = kmscap_recv(sock, m.data.data(), m.data.size(), m.fds, KMSCAP_MAX_BUFFERS, &m.nfds,
                                  MSG_DONTWAIT);
    if (n == -EAGAIN) return 0;
    if (n == -EMSGSIZE) {  // not a message we know; kmscap_recv already closed its fds
        m.data.clear();
        return 1;
    }
    if (n == 0) return -ECONNRESET;
    if (n < 0) return static_cast<int>(n);
    m.data.resize(static_cast<size_t>(n));
    return 1;
}

std::string server_error(const Msg& m) {
    const auto* e = reinterpret_cast<const kmscap_error*>(m.data.data());
    return "kmscap error " + std::to_string(e->code) + ": " + fixed(e->message);
}

// Waits for a reply of one type, dropping anything else that comes first. An ERROR ends the
// wait: kmscap refused the request.
Status wait_for(int sock, uint16_t type, size_t size, Msg& out) {
    const int64_t until = now_ms() + kReplyTimeoutMs;
    for (;;) {
        const int64_t left = until - now_ms();
        if (left <= 0) return fail(Status::NoServer, "no reply from kmscap");
        const int r = recv_msg(sock, out, static_cast<int>(left));
        if (r < 0) return fail(Status::NoServer, "kmscap closed the connection");
        if (r == 0) continue;
        if (out.is(KMSCAP_MSG_ERROR, sizeof(kmscap_error))) {
            out.close_fds();
            return fail(Status::Failed, server_error(out));
        }
        if (out.is(type, size)) return Status::Ok;
        out.close_fds();
    }
}

std::vector<std::string> socket_paths(const Options& opt) {
    if (!opt.socket.empty()) return {opt.socket};
    std::vector<std::string> paths;
    const char* rd = std::getenv("XDG_RUNTIME_DIR");
    if (rd && *rd) paths.push_back(std::string(rd) + "/" KMSCAP_SOCKET_NAME);
    paths.push_back("/run/kmscap/" KMSCAP_SOCKET_NAME);
    return paths;
}

// Returns a connected socket, or -errno.
int connect_to(const std::string& path) {
    sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) return -ENAMETOOLONG;
    const int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (s < 0) return -errno;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        const int e = errno;
        close(s);
        return -e;
    }
    return s;
}

// Connects to the first socket kmscap answers on and says HELLO. Returns the socket, or -1
// with the reason in status.
int connect_hello(const Options& opt, Status& status) {
    int sock = -1;
    std::string tried;
    for (const std::string& path : socket_paths(opt)) {
        const int s = connect_to(path);
        if (s >= 0) {
            sock = s;
            break;
        }
        tried += (tried.empty() ? "" : ", ") + path + " (" + std::strerror(-s) + ")";
    }
    if (sock < 0) {
        status = fail(Status::NoServer, "cannot connect to kmscap at " + tried + ". Is kmscap running?");
        return -1;
    }

    kmscap_hello hello{};
    kmscap_init_header(&hello.h, KMSCAP_MSG_HELLO, sizeof(hello));
    hello.client_version = KMSCAP_PROTOCOL_VERSION;
    Msg m;
    if (kmscap_send(sock, &hello, sizeof(hello), nullptr, 0) != 0)
        status = fail(Status::NoServer, "cannot send to kmscap");
    else
        status = wait_for(sock, KMSCAP_MSG_HELLO_REPLY, sizeof(kmscap_hello_reply), m);
    if (status != Status::Ok) {
        close(sock);
        return -1;
    }
    return sock;
}

// Connects (again), says HELLO and sends START. Returns once STARTED arrives; BUFFERS follows.
Status open_stream(uint32_t transport) {
    disconnect();

    Status s = Status::Ok;
    g.sock = connect_hello(g.opt, s);
    if (g.sock < 0) return s;

    Msg m;
    kmscap_start st{};
    kmscap_init_header(&st.h, KMSCAP_MSG_START, sizeof(st));
    std::snprintf(st.monitor, sizeof(st.monitor), "%s", g.opt.monitor.c_str());
    st.transport = transport;
    st.buffer_count = g.opt.buffers;
    st.flags = (g.opt.cursor ? 0u : static_cast<uint32_t>(KMSCAP_START_NO_CURSOR)) |
               (g.opt.every_vblank ? static_cast<uint32_t>(KMSCAP_START_EVERY_VBLANK) : 0u);
    st.max_fps = g.opt.max_fps;
    if (kmscap_send(g.sock, &st, sizeof(st), nullptr, 0) != 0) return fail(Status::NoServer, "cannot send to kmscap");
    s = wait_for(g.sock, KMSCAP_MSG_STARTED, sizeof(kmscap_started), m);
    if (s != Status::Ok) return s;

    const auto* started = reinterpret_cast<const kmscap_started*>(m.data.data());
    g.transport = transport;
    log("capturing " + fixed(started->monitor) + " over " + transport_name(started->transport));
    return Status::Ok;
}

// Maps a new generation of buffers. If DMA-BUFs can't be read by the CPU here (NVIDIA, or
// mmap refused), restarts the stream with shared memory; its BUFFERS arrives later.
Status take_buffers(Msg& m) {
    drop_pending();  // a picture in the old generation's buffers: a newer one will follow
    unmap_all();

    kmscap_buffers b;
    std::memcpy(&b, m.data.data(), sizeof(b));

    std::string why;
    const uint64_t row = static_cast<uint64_t>(b.width) * 4;
    if (b.fourcc != KMSCAP_FOURCC_XRGB8888) why = "unexpected pixel format";
    else if (b.modifier != KMSCAP_MOD_LINEAR) why = "tiled buffers, which the CPU can't read";
    else if (b.width == 0 || b.height == 0 || b.width > kMaxSide || b.height > kMaxSide) why = "bad frame size";
    else if (b.stride < row) why = "row stride smaller than a row";
    else if (b.count == 0 || b.count != static_cast<uint32_t>(m.nfds)) why = "wrong number of buffers";
    else if (b.size < static_cast<uint64_t>(b.offset) + static_cast<uint64_t>(b.stride) * (b.height - 1) + row)
        why = "buffers smaller than a frame";

    // Take ownership of every fd, so unmap_all() closes them on any path.
    for (int i = 0; i < m.nfds; ++i) {
        Mapping mp;
        mp.fd = m.fds[i];
        mp.size = static_cast<size_t>(b.size);
        if (why.empty()) {
            void* addr = mmap(nullptr, mp.size, PROT_READ, MAP_SHARED, mp.fd, 0);
            if (addr == MAP_FAILED) why = std::string("cannot map a buffer: ") + std::strerror(errno);
            else mp.addr = addr;
        }
        g.maps.push_back(mp);
    }
    m.nfds = 0;

    if (why.empty()) {
        g.bufs = b;
        g.have_bufs = true;
        g.monitor_off = false;
        log(std::to_string(b.width) + "x" + std::to_string(b.height) + " from " + fixed(b.monitor) + ", " +
            transport_name(b.transport) + ", " + std::to_string(b.count) + " buffers");
        return Status::Ok;
    }

    unmap_all();
    if (b.transport == KMSCAP_TRANSPORT_DMABUF && g.transport != KMSCAP_TRANSPORT_SHM) {
        log("DMA-BUFs not usable here (" + why + "); switching to shared memory");
        return open_stream(KMSCAP_TRANSPORT_SHM);
    }
    return fail(Status::NoBuffers, "cannot use kmscap's buffers: " + why);
}

// Keeps only the newest picture: an older one not yet copied out is given back unread.
void take_frame(const Msg& m) {
    kmscap_frame f;
    std::memcpy(&f, m.data.data(), sizeof(f));
    if (!g.have_bufs || f.generation != g.bufs.generation || f.buffer >= g.maps.size() || !g.maps[f.buffer].addr) {
        send_release(f.generation, f.buffer);  // an old generation, or nothing we can read
        return;
    }
    drop_pending();
    g.pending = f;
    g.have_pending = true;
}

// Copies the pending picture into g.picture with rows of exactly width*4 bytes (what
// compress_frame() expects), then gives the buffer back to kmscap.
void copy_pending() {
    const kmscap_buffers& b = g.bufs;
    const Mapping& mp = g.maps[g.pending.buffer];
    const size_t w = b.width, h = b.height, row = w * 4;
    const bool dmabuf = b.transport == KMSCAP_TRANSPORT_DMABUF;

    auto sync = [&](uint64_t flags) {
        dma_buf_sync s{};
        s.flags = flags;
        while (ioctl(mp.fd, DMA_BUF_IOCTL_SYNC, &s) != 0 && (errno == EINTR || errno == EAGAIN)) {
        }
    };

    if (dmabuf) sync(DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    g.picture.resize(row * h);
    const unsigned char* src = static_cast<const unsigned char*>(mp.addr) + b.offset;
    if (b.stride == row) {
        std::memcpy(g.picture.data(), src, row * h);
    } else {
        for (size_t y = 0; y < h; ++y) std::memcpy(g.picture.data() + y * row, src + y * b.stride, row);
    }
    if (dmabuf) sync(DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);

    send_release(g.pending.generation, g.pending.buffer);
    g.have_pending = false;
    g.have_picture = true;
    g.width = static_cast<int>(w);
    g.height = static_cast<int>(h);
    g.seq = g.pending.frame_seq;
    g.cursor = (g.pending.flags & KMSCAP_FRAME_CURSOR_VISIBLE) != 0;
}

// Handles one message. Returns Ok, or the status that ends the stream. errors_fatal: an ERROR
// ends the stream (while starting); otherwise it is only logged.
Status handle(Msg& m, bool errors_fatal) {
    const kmscap_header* h = m.header();
    Status s = Status::Ok;
    if (h && h->magic == KMSCAP_MAGIC && h->version == KMSCAP_PROTOCOL_VERSION) {
        switch (h->type) {
            case KMSCAP_MSG_BUFFERS:
                if (m.is(KMSCAP_MSG_BUFFERS, sizeof(kmscap_buffers))) s = take_buffers(m);
                break;
            case KMSCAP_MSG_FRAME:
                if (m.is(KMSCAP_MSG_FRAME, sizeof(kmscap_frame))) take_frame(m);
                break;
            case KMSCAP_MSG_EVENT:
                if (m.is(KMSCAP_MSG_EVENT, sizeof(kmscap_event))) {
                    const auto* e = reinterpret_cast<const kmscap_event*>(m.data.data());
                    static const char* names[] = {"event", "monitor lost", "monitor restored", "format changed",
                                                  "warning"};
                    if (e->code == KMSCAP_EVENT_MONITOR_LOST) g.monitor_off = true;
                    log(std::string(e->code < 5 ? names[e->code] : names[0]) + " (" + fixed(e->monitor) + ")" +
                        (e->message[0] ? ": " + fixed(e->message) : ""));
                }
                break;
            case KMSCAP_MSG_ERROR:
                if (m.is(KMSCAP_MSG_ERROR, sizeof(kmscap_error))) {
                    if (errors_fatal) s = fail(Status::Failed, server_error(m));
                    else log(server_error(m));
                }
                break;
            case KMSCAP_MSG_STOPPED:
                s = fail(Status::Failed, "kmscap stopped the stream");
                break;
            default:
                break;
        }
    }
    m.close_fds();  // fds of anything not taken above
    return s;
}

void fill(Frame& out, bool fresh) {
    out.data = g.picture.data();
    out.width = g.width;
    out.height = g.height;
    out.fresh = fresh;
    out.seq = g.seq;
    out.cursor = g.cursor;
}

}  // namespace

Status start(const Options& options, StreamInfo* info) {
    stop();
    g.opt = options;
    g.error.clear();

    Status s = open_stream(options.shm_only ? KMSCAP_TRANSPORT_SHM : KMSCAP_TRANSPORT_AUTO);
    if (s != Status::Ok) {
        disconnect();
        return s;
    }

    // Wait for the first buffers, so the size is known, or for word that the monitor is off.
    const int64_t until = now_ms() + kReplyTimeoutMs;
    while (!g.have_bufs && !g.monitor_off) {
        const int64_t left = until - now_ms();
        if (left <= 0) {
            disconnect();
            return fail(Status::NoBuffers, "kmscap sent no frame buffers");
        }
        Msg m;
        const int r = recv_msg(g.sock, m, static_cast<int>(left));
        if (r < 0) {
            disconnect();
            return fail(Status::NoServer, "kmscap closed the connection");
        }
        if (r == 0) continue;
        s = handle(m, true);
        if (s != Status::Ok) {
            disconnect();
            return s;
        }
    }

    if (info) {
        *info = StreamInfo();
        if (g.have_bufs) {
            info->width = static_cast<int>(g.bufs.width);
            info->height = static_cast<int>(g.bufs.height);
            info->monitor = fixed(g.bufs.monitor);
            info->shm = g.bufs.transport == KMSCAP_TRANSPORT_SHM;
        }
        info->monitor_off = !g.have_bufs;
    }
    return Status::Ok;
}

Status get_frame(Frame& out, int timeout_ms) {
    out = Frame();
    if (g.sock < 0) {
        // Keep the reason the stream ended in last_error(); don't log it again on every call.
        if (g.error.empty()) g.error = "not connected to kmscap (start() was not called)";
        return Status::NoServer;
    }

    const int64_t until = now_ms() + std::max(timeout_ms, 0);
    for (;;) {
        // Drain everything already queued (wait 0); wait for more only while nothing is pending.
        const int wait = g.have_pending ? 0 : static_cast<int>(std::max<int64_t>(until - now_ms(), 0));
        Msg m;
        const int r = recv_msg(g.sock, m, wait);
        if (r < 0) {
            disconnect();
            return fail(Status::NoServer, "lost the connection to kmscap");
        }
        if (r > 0) {
            const Status s = handle(m, false);
            if (s != Status::Ok) {
                disconnect();
                return s;
            }
            if (g.have_pending || now_ms() < until) continue;
            break;  // time is up and only non-frame messages came
        }
        // Nothing more queued.
        if (g.have_pending) {
            copy_pending();
            fill(out, true);
            return Status::Ok;
        }
        if (now_ms() >= until) break;
    }

    if (!g.have_picture) return Status::NoFrame;
    fill(out, false);
    return Status::Ok;
}

void stop() {
    disconnect();
    g.monitor_off = false;
    g.have_picture = false;
    g.picture.clear();
    g.width = g.height = 0;
    g.seq = 0;
    g.cursor = false;
}

Status monitor_size(const Options& options, int& width, int& height, std::string* monitor) {
    Status s = Status::Ok;
    const int sock = connect_hello(options, s);
    if (sock < 0) return s;

    kmscap_header req{};
    kmscap_init_header(&req, KMSCAP_MSG_LIST_MONITORS, sizeof(req));
    Msg m;
    if (kmscap_send(sock, &req, sizeof(req), nullptr, 0) != 0)
        s = fail(Status::NoServer, "cannot send to kmscap");
    else
        s = wait_for(sock, KMSCAP_MSG_MONITOR_LIST, sizeof(kmscap_monitor_list), m);
    close(sock);
    if (s != Status::Ok) return s;

    // Same choice START makes: the DEFAULT-flagged monitor for an empty name, else the one named
    // "NAME" or "cardN:NAME".
    const auto* list = reinterpret_cast<const kmscap_monitor_list*>(m.data.data());
    const uint32_t count = std::min<uint32_t>(list->count, KMSCAP_MAX_MONITORS);
    for (uint32_t i = 0; i < count; ++i) {
        const kmscap_monitor_info& mi = list->monitors[i];
        const std::string name = fixed(mi.name);
        const bool hit = options.monitor.empty()
                             ? (mi.flags & KMSCAP_MONITOR_DEFAULT) != 0
                             : (options.monitor == name || options.monitor == fixed(mi.card) + ":" + name);
        if (!hit) continue;
        if (!(mi.flags & KMSCAP_MONITOR_ACTIVE) || mi.width == 0 || mi.height == 0)
            return fail(Status::Failed, "monitor " + name + " is off");
        width = static_cast<int>(mi.width);
        height = static_cast<int>(mi.height);
        if (monitor) *monitor = name;
        return Status::Ok;
    }
    return fail(Status::Failed, options.monitor.empty() ? "kmscap reports no active monitor"
                                                        : "kmscap has no monitor " + options.monitor);
}

const std::string& last_error() { return g.error; }

}  // namespace kmscapture
