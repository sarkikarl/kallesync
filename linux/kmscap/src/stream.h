// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// One client's capture stream: a Reader (KMS or synthetic), a compositor (GPU or CPU), and
// a pool of output buffers the client borrows frame by frame.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gpu.h"
#include "reader.h"
#include "util.h"

namespace kmscap {

class Outbox {
public:
    virtual ~Outbox() = default;
    virtual bool send(const void* msg, size_t len, const int* fds = nullptr, int nfds = 0) = 0;
};

struct ServerConfig {
    bool synthetic = false;
    SyntheticOptions synth;
};

struct StartParams {
    std::string monitor;
    uint32_t transport = 0;  // kmscap_transport
    uint32_t buffers = 4;
    uint32_t flags = 0;      // kmscap_start_flags
    uint32_t max_fps = 0;
};

class Stream {
public:
    Stream(Outbox& out, const ServerConfig& cfg, const StartParams& p);
    ~Stream();
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    // Sets up capture and sends STARTED + BUFFERS. On failure returns false with a
    // kmscap_error_code and message (nothing is sent).
    bool start(uint32_t& code, std::string& err);

    int poll_fd() const;
    int timeout_ms() const;
    // Call after every poll() return; readable = poll_fd() had POLLIN.
    void service(bool readable);
    void release(uint32_t generation, uint32_t buffer);
    void hotplug();
    // True once the stream hit an error it reported and cannot recover from.
    bool failed() const { return failed_; }

private:
    struct Buffer {
        Gpu::Target target;  // DMA-BUF transport
        Fd memfd;            // SHM transport
        uint8_t* map = nullptr;
        size_t size = 0;
        bool busy = false;
    };

    bool setup(uint32_t& code, std::string& err);
    void teardown();
    bool alloc_buffers(uint32_t w, uint32_t h, std::string& err);
    void free_buffers();
    bool send_buffers();
    void probe_source(Scanout& s);
    void tick(const Tick& t);
    void lose(const std::string& why, bool restart_reader);
    void try_restore();
    void send_event(uint32_t code, const std::string& msg);
    void send_error(uint32_t code, const std::string& msg);

    Outbox& out_;
    ServerConfig cfg_;
    StartParams p_;

    std::unique_ptr<Reader> reader_;
    std::unique_ptr<Gpu> gpu_;
    Gpu::Target readback_;        // SHM via GPU: render here, then glReadPixels into the buffer
    uint32_t transport_ = 0;      // resolved: DMABUF or SHM
    std::string target_monitor_;  // "card1:HDMI-A-1" once known; the stream sticks to it

    std::vector<Buffer> bufs_;
    uint32_t generation_ = 0;
    uint32_t width_ = 0, height_ = 0, refresh_mhz_ = 0;
    uint32_t source_fourcc_ = 0;
    uint64_t source_modifier_ = 0;

    bool waiting_ = false;   // monitor gone or off: no frames, retrying
    bool off_ = false;       // CRTC off (reader kept)
    bool lost_reported_ = false;  // MONITOR_LOST sent; next success is MONITOR_RESTORED
    int64_t retry_at_ = 0;
    bool failed_ = false;

    // Change detection against the previous vblank's plane state.
    bool have_seen_ = false;
    std::vector<Layer> seen_layers_;
    uint64_t seen_cursor_ = 0;
    // The client does not have the current picture yet: it changed, the buffers are new, or the
    // last capture failed. Stays set while no buffer is free or the fps cap holds it.
    bool owed_ = false;
    bool owed_new_ = false;      // ...because the picture changed (vblank below is when)
    bool owed_blocked_ = false;  // ...and sending it failed (no free buffer, capture error)
    uint64_t owed_seq_ = 0;
    int64_t owed_ns_ = 0;

    uint64_t frame_seq_ = 0;
    uint32_t missed_acc_ = 0;
    uint32_t dropped_acc_ = 0;
    int64_t last_sent_ns_ = 0;
    int consecutive_errors_ = 0;
    int64_t last_err_log_ = 0;
};

}  // namespace kmscap
