// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// A Reader paces capture (vblank events or a timer) and describes the current scanout.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "monitors.h"
#include "scanout.h"

namespace kmscap {

struct Tick {
    uint64_t seq = 0;      // vblank counter (or timer count)
    int64_t ns = 0;        // CLOCK_MONOTONIC of that vblank
    uint32_t missed = 0;   // vblanks skipped since the previous tick
    bool timer = false;    // true if not from a real vblank event
};

enum class ReadStatus {
    Ok,
    Off,          // monitor off / CRTC disabled: no frame
    Reconfigure,  // size, CRTC or planes changed: set up again
    Transient,    // this frame could not be read (fb went away mid-read); try next tick
    Fatal,        // permission or device error
};

class Reader {
public:
    virtual ~Reader() = default;

    virtual std::string monitor_name() const = 0;  // "card1:HDMI-A-1"
    virtual std::string short_name() const = 0;    // "HDMI-A-1"
    // fd for the GPU (a render node when there is one), or -1 for none (CPU path only).
    virtual int gpu_fd() const = 0;
    // fd of the KMS device for dumb-buffer mapping on the CPU path, or -1.
    virtual int kms_fd() const = 0;
    virtual bool synthetic() const { return false; }
    virtual bool hdr() const { return false; }

    // Pacing. poll() the fd (if >= 0) for POLLIN with the timeout, then call on_poll().
    virtual int poll_fd() const = 0;
    virtual int timeout_ms() const = 0;
    virtual std::optional<Tick> on_poll(bool readable) = 0;

    // Reads plane positions and framebuffer ids: cheap, no fds. Fills width/height/refresh,
    // layers (fb == nullptr) and cursor_state.
    virtual ReadStatus sample(Scanout& s, std::string& err) = 0;
    // Exports the framebuffers of the sampled layers, and the cursor image if wanted.
    virtual ReadStatus resolve(Scanout& s, bool want_cursor, std::string& err) = 0;
};

// Opens the monitor's card for capture. On failure returns nullptr, with err and
// *permission = true if it failed for lack of CAP_SYS_ADMIN.
std::unique_ptr<Reader> make_kms_reader(const MonitorDesc& m, std::string& err, bool* permission);

struct SyntheticOptions {
    bool gpu = false;          // render the pattern into a GPU buffer (tiled if possible)
    std::string device;        // render node for gpu mode; "" = first one
    uint32_t fourcc = 0;       // source format; 0 = XRGB8888
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t fps = 60;
    double resize_every_s = 0; // > 0: switch between two sizes this often
};
std::unique_ptr<Reader> make_synthetic_reader(const SyntheticOptions& o, std::string& err);

}  // namespace kmscap
