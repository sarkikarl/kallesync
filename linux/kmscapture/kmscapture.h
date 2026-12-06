// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
//
// kmscapture: KalleSync's screen capture through the kmscap server.
//
// Used by capture.cpp. kmscap reads the monitor straight from KMS/DRM, so it works under
// Wayland and Xorg alike, and it draws the cursor into the frame itself.
//
// License boundary: KalleSync is MIT and the kmscap server is GPL-3.0. This module talks to the
// server only over its Unix socket, and includes only kmscap's MIT protocol headers
// (linux/kmscap/protocol). Never include or copy anything from linux/kmscap/src.
//
// Frames come out as bytes B,G,R,X with rows of exactly width*4 bytes. Pass them straight to
// compress_frame(data, width, height, TJPF_RGBX, quality).
//
// Use it from one thread (the capture thread); one stream at a time.
//
//   kmscapture::StreamInfo info;
//   if (kmscapture::start(kmscapture::Options(), &info) != kmscapture::Status::Ok) {
//       ... report the error, return ...
//   }
//   while (running) {
//       kmscapture::Frame f;
//       kmscapture::Status s = kmscapture::get_frame(f, 100);
//       if (s == kmscapture::Status::Ok) {
//           CompressedFrame jpeg = compress_frame(f.data, f.width, f.height, TJPF_RGBX, quality);
//           ...
//       } else if (s != kmscapture::Status::NoFrame) {
//           ... the stream is gone: report it, stop(), and start() again later ...
//       }
//   }
//   kmscapture::stop();
#pragma once

#include <cstdint>
#include <string>

namespace kmscapture {

// Suggested mapping to KalleSync's AppErr codes (protocol.h), which Windows already knows:
//   NoServer -> AE_DISPLAY, NoBuffers -> AE_SHM,
//   Failed   -> AE_DISPLAY from start(), AE_CAPTURE from get_frame().
enum class Status {
    Ok,         // start(): streaming. get_frame(): out holds a picture.
    NoFrame,    // get_frame() only: no picture yet (just started, or the monitor is off).
    NoServer,   // kmscap is not running, refused the connection, or went away.
    NoBuffers,  // kmscap's frame buffers can't be read, or none came.
    Failed,     // kmscap refused the request (no such monitor, no permission, ...) or stopped.
};

struct Options {
    // Socket to connect to. Empty: try $XDG_RUNTIME_DIR/kmscap.sock (kmscap run as the
    // logged-in user), then /run/kmscap/kmscap.sock (kmscap run as root).
    std::string socket;
    // Monitor to capture, e.g. "HDMI-A-1" or "card1:DP-2". Empty: kmscap's default monitor.
    std::string monitor;
    // Draw the cursor into frames.
    bool cursor = true;
    // Get a frame every refresh, even when nothing changed. Off: kmscap only sends a frame when
    // the screen changes. Turn it on if the picture freezes on an Xorg session: drawing there
    // without page flips is invisible to kmscap otherwise. Costs GPU work on the server.
    bool every_vblank = false;
    // Use shared memory from the start instead of trying DMA-BUF first. On discrete GPUs
    // reading a DMA-BUF with the CPU can be slower than shared memory.
    bool shm_only = false;
    // At most this many frames per second from the server. 0: every new picture.
    uint32_t max_fps = 0;
    // Number of buffers kmscap rotates through, 2-8. 0: kmscap's default (4).
    uint32_t buffers = 0;
};

struct StreamInfo {
    int width = 0;            // 0 if the monitor was off at start(); frames carry their own size
    int height = 0;
    std::string monitor;      // the monitor kmscap picked, e.g. "HDMI-A-1"
    bool shm = false;         // true: shared memory, false: DMA-BUF
    bool monitor_off = false; // the monitor was off at start(); frames follow when it comes back
};

struct Frame {
    const unsigned char* data = nullptr; // B,G,R,X, rows of width*4 bytes. Valid until the
                                         // next get_frame() or stop().
    int width = 0;            // can change between frames (resolution change, hotplug)
    int height = 0;
    bool fresh = false;       // true: a new picture since the last call.
                              // false: nothing changed on screen; same picture as last time.
    uint64_t seq = 0;         // kmscap's frame number
    bool cursor = false;      // the cursor is drawn into this picture
};

// Connects to kmscap and starts the stream. Waits up to 5 s for the first frame buffers, so
// info->width and info->height are known on return. Stops any stream already running.
Status start(const Options& options = Options(), StreamInfo* info = nullptr);

// Returns the newest picture. Waits up to timeout_ms for the screen to change; if it doesn't,
// returns the previous picture again with fresh = false (the screen is unchanged, so that is
// still what it shows). timeout_ms = 0 never waits. Older pictures still queued are skipped.
Status get_frame(Frame& out, int timeout_ms);

// Ends the stream and closes the connection. Frame::data pointers become invalid.
void stop();

// Asks kmscap for the monitor options.monitor names (empty: kmscap's default, the one start()
// captures) and gives its current mode size, without starting a stream. Uses its own connection,
// so a running stream is not touched. NoServer: kmscap can't be reached. Failed: no such monitor,
// or it is off.
Status monitor_size(const Options& options, int& width, int& height, std::string* monitor = nullptr);

// Text of the last error, for logs.
const std::string& last_error();

}  // namespace kmscapture
