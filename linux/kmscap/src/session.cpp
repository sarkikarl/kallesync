// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
#include "session.h"

#include <cerrno>
#include <cstring>

#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>

#include "kmscap_ipc.h"
#include "monitors.h"

namespace kmscap {

Session::Session(Fd sock, int id, uid_t uid, pid_t pid, const ServerConfig& cfg, int reap_fd)
    : sock_(std::move(sock)), id_(id), uid_(uid), pid_(pid), cfg_(cfg), reap_fd_(reap_fd) {
    wake_fd_.reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
    // A client that stops reading must not stall capture forever.
    timeval tv{2, 0};
    setsockopt(sock_.get(), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

Session::~Session() {
    request_stop();
    join();
}

void Session::start() { thread_ = std::thread([this] { run(); }); }

void Session::wake() {
    const uint64_t one = 1;
    if (write(wake_fd_.get(), &one, sizeof(one)) < 0) {
    }
}

void Session::notify_hotplug() {
    hotplug_ = true;
    wake();
}

void Session::request_stop() {
    stop_ = true;
    wake();
}

void Session::join() {
    if (thread_.joinable()) thread_.join();
}

bool Session::send(const void* msg, size_t len, const int* fds, int nfds) {
    if (broken_) return false;
    const int r = kmscap_send(sock_.get(), msg, len, fds, nfds);
    if (r != 0) {
        LOG_I("client %d: send failed (%s); closing", id_, std::strerror(-r));
        broken_ = true;
        return false;
    }
    return true;
}

void Session::reply_error(uint32_t code, const std::string& msg) {
    kmscap_error e{};
    kmscap_init_header(&e.h, KMSCAP_MSG_ERROR, sizeof(e));
    e.code = code;
    copy_str(e.message, msg);
    send(&e, sizeof(e), nullptr, 0);
}

bool Session::handle(const void* buf, ssize_t len) {
    const auto* h = static_cast<const kmscap_header*>(buf);
    if (len < static_cast<ssize_t>(sizeof(*h)) || h->magic != KMSCAP_MAGIC) {
        reply_error(KMSCAP_ERR_BAD_REQUEST, "not a kmscap message");
        return false;
    }
    if (h->version != KMSCAP_PROTOCOL_VERSION) {
        reply_error(KMSCAP_ERR_VERSION, strfmt("protocol version %u not supported (server speaks %u)", h->version,
                                               KMSCAP_PROTOCOL_VERSION));
        return false;
    }

    switch (h->type) {
        case KMSCAP_MSG_HELLO: {
            if (!kmscap_check(buf, len, KMSCAP_MSG_HELLO, sizeof(kmscap_hello))) break;
            kmscap_hello_reply r{};
            kmscap_init_header(&r.h, KMSCAP_MSG_HELLO_REPLY, sizeof(r));
            r.server_version = KMSCAP_PROTOCOL_VERSION;
            copy_str(r.server_name, "kmscap " KMSCAP_VERSION_STRING);
            hello_ = true;
            return send(&r, sizeof(r), nullptr, 0);
        }
        case KMSCAP_MSG_LIST_MONITORS: {
            if (!kmscap_check(buf, len, KMSCAP_MSG_LIST_MONITORS, sizeof(kmscap_header))) break;
            if (!hello_) break;
            kmscap_monitor_list r{};
            kmscap_init_header(&r.h, KMSCAP_MSG_MONITOR_LIST, sizeof(r));
            if (cfg_.synthetic) {
                auto& m = r.monitors[0];
                copy_str(m.name, "TEST-1");
                copy_str(m.description, cfg_.synth.gpu ? "kmscap test pattern (GPU)" : "kmscap test pattern (CPU)");
                copy_str(m.card, "synthetic");
                copy_str(m.driver, "kmscap");
                m.width = cfg_.synth.width;
                m.height = cfg_.synth.height;
                m.refresh_mhz = cfg_.synth.fps * 1000;
                m.flags = KMSCAP_MONITOR_CONNECTED | KMSCAP_MONITOR_ACTIVE | KMSCAP_MONITOR_DEFAULT;
                r.count = 1;
            } else {
                for (const auto& d : enumerate_monitors()) {
                    if (r.count >= KMSCAP_MAX_MONITORS) break;
                    auto& m = r.monitors[r.count++];
                    copy_str(m.name, d.name);
                    copy_str(m.description, d.description);
                    copy_str(m.card, d.card);
                    copy_str(m.driver, d.driver);
                    m.connector_id = d.connector_id;
                    m.crtc_id = d.active ? d.crtc_id : 0;
                    m.width = d.width;
                    m.height = d.height;
                    m.refresh_mhz = d.refresh_mhz;
                    m.flags = (d.connected ? KMSCAP_MONITOR_CONNECTED : 0) | (d.active ? KMSCAP_MONITOR_ACTIVE : 0) |
                              (d.hdr ? KMSCAP_MONITOR_HDR : 0) | (d.is_default ? KMSCAP_MONITOR_DEFAULT : 0);
                }
            }
            return send(&r, sizeof(r), nullptr, 0);
        }
        case KMSCAP_MSG_START: {
            if (!kmscap_check(buf, len, KMSCAP_MSG_START, sizeof(kmscap_start)) || !hello_) break;
            if (stream_) {
                reply_error(KMSCAP_ERR_STATE, "already streaming; send STOP first");
                return true;
            }
            const auto* m = static_cast<const kmscap_start*>(buf);
            StartParams p;
            p.monitor = from_fixed(m->monitor);
            p.transport = m->transport;
            p.buffers = m->buffer_count ? m->buffer_count : KMSCAP_DEFAULT_BUFFERS;
            p.flags = m->flags;
            p.max_fps = m->max_fps;
            if (p.transport > KMSCAP_TRANSPORT_SHM || p.buffers < KMSCAP_MIN_BUFFERS || p.buffers > KMSCAP_MAX_BUFFERS) {
                reply_error(KMSCAP_ERR_BAD_REQUEST, strfmt("bad START: transport %u, %u buffers (allowed %d-%d)",
                                                           p.transport, p.buffers, KMSCAP_MIN_BUFFERS, KMSCAP_MAX_BUFFERS));
                return true;
            }
            stream_ = std::make_unique<Stream>(*this, cfg_, p);
            uint32_t code = 0;
            std::string err;
            if (!stream_->start(code, err)) {
                stream_.reset();
                LOG_W("client %d: START failed: %s", id_, err.c_str());
                reply_error(code ? code : static_cast<uint32_t>(KMSCAP_ERR_INTERNAL), err);
            }
            return true;
        }
        case KMSCAP_MSG_STOP: {
            if (!kmscap_check(buf, len, KMSCAP_MSG_STOP, sizeof(kmscap_header))) break;
            stream_.reset();
            kmscap_header r{};
            kmscap_init_header(&r, KMSCAP_MSG_STOPPED, sizeof(r));
            return send(&r, sizeof(r), nullptr, 0);
        }
        case KMSCAP_MSG_RELEASE: {
            if (!kmscap_check(buf, len, KMSCAP_MSG_RELEASE, sizeof(kmscap_release))) break;
            const auto* m = static_cast<const kmscap_release*>(buf);
            if (stream_) stream_->release(m->generation, m->buffer);
            return true;
        }
        default:
            break;
    }
    reply_error(KMSCAP_ERR_BAD_REQUEST, strfmt("unexpected or malformed message type %u (size %zd)%s", h->type, len,
                                               hello_ ? "" : "; send HELLO first"));
    return true;
}

void Session::run() {
    pthread_setname_np(pthread_self(), strfmt("client-%d", id_).c_str());
    LOG_I("client %d connected (uid %u, pid %d)", id_, static_cast<unsigned>(uid_), static_cast<int>(pid_));

    while (!stop_ && !broken_) {
        pollfd pfd[3];
        nfds_t n = 0;
        pfd[n++] = {sock_.get(), POLLIN, 0};
        pfd[n++] = {wake_fd_.get(), POLLIN, 0};
        const int sfd = stream_ ? stream_->poll_fd() : -1;
        if (sfd >= 0) pfd[n++] = {sfd, POLLIN, 0};
        const int timeout = stream_ ? stream_->timeout_ms() : -1;

        const int r = poll(pfd, n, timeout);
        if (r < 0) {
            if (errno == EINTR) continue;
            LOG_E("client %d: poll: %s", id_, std::strerror(errno));
            break;
        }

        if (pfd[1].revents & POLLIN) {
            uint64_t v;
            while (read(wake_fd_.get(), &v, sizeof(v)) > 0) {
            }
            if (stop_) break;
            if (hotplug_.exchange(false) && stream_) stream_->hotplug();
        }

        if (pfd[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            bool closed = false;
            for (;;) {
                alignas(8) unsigned char buf[512];
                int fds[KMSCAP_MAX_BUFFERS];
                int nfds = 0;
                const ssize_t len = kmscap_recv(sock_.get(), buf, sizeof(buf), fds, KMSCAP_MAX_BUFFERS, &nfds, MSG_DONTWAIT);
                for (int i = 0; i < nfds; ++i) close(fds[i]);  // clients never send fds
                if (len == -EAGAIN || len == -EWOULDBLOCK) break;
                if (len <= 0) {
                    closed = true;
                    break;
                }
                if (!handle(buf, len)) {
                    closed = true;
                    break;
                }
            }
            if (closed) break;
        }

        if (stream_) {
            stream_->service(sfd >= 0 && (pfd[n - 1].revents & POLLIN));
            if (stream_->failed()) {
                LOG_W("client %d: stream stopped after an unrecoverable error", id_);
                stream_.reset();
                kmscap_header stopped{};
                kmscap_init_header(&stopped, KMSCAP_MSG_STOPPED, sizeof(stopped));
                send(&stopped, sizeof(stopped), nullptr, 0);
            }
        }
    }

    stream_.reset();  // EGL/GBM objects are released on the thread that made them
    LOG_I("client %d disconnected", id_);
    finished_ = true;
    const uint64_t one = 1;
    if (write(reap_fd_, &one, sizeof(one)) < 0) {
    }
}

}  // namespace kmscap
