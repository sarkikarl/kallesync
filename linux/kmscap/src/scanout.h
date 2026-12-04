// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// What is on one monitor at one vblank: the planes of its CRTC in z-order, each with a
// framebuffer (exported as DMA-BUF fds) and its source/destination rectangles, plus the
// cursor image. Readers (KMS, synthetic) fill this; compositors (GPU, CPU) draw it.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "util.h"

namespace kmscap {

// DRM plane blend modes ("pixel blend mode" property).
enum class Blend { Opaque, Premultiplied, Coverage };

// One framebuffer, as DMA-BUF fds. The fds are owned here.
struct FbDesc {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t fourcc = 0;
    uint64_t modifier = 0x00ffffffffffffffull;  // DRM_FORMAT_MOD_INVALID: implicit layout
    int planes = 0;
    std::array<Fd, 4> fds;
    std::array<uint32_t, 4> offsets{};
    std::array<uint32_t, 4> pitches{};

    // Identity for import caching: the DRM framebuffer id and the inode of plane 0's
    // DMA-BUF (unique while we hold the fd, so an fb id reused for a new buffer is caught).
    uint32_t fb_id = 0;
    uint64_t inode = 0;

    // YUV hints from the plane properties (COLOR_ENCODING / COLOR_RANGE): 0 = BT.601,
    // 1 = BT.709, 2 = BT.2020; range 0 = limited, 1 = full.
    int color_encoding = 0;
    int color_range = 0;

    // Valid only while the reader's GEM handles are open (CPU path: dumb-buffer mapping).
    uint32_t gem_handle0 = 0;
};

// Cursor image in R,G,B,A byte order, premultiplied (as KMS cursor planes are).
struct CursorImage {
    bool visible = false;
    int32_t x = 0;  // destination top-left on the CRTC, in pixels
    int32_t y = 0;
    uint32_t dst_w = 0;
    uint32_t dst_h = 0;
    uint32_t src_w = 0;
    uint32_t src_h = 0;
    std::vector<uint8_t> rgba;  // src_w * src_h * 4
    uint64_t serial = 0;        // changes whenever rgba changes
};

struct Layer {
    uint32_t plane_id = 0;
    uint64_t zpos = 0;
    uint32_t fb_id = 0;
    // Source rectangle in framebuffer pixels (KMS gives 16.16 fixed point).
    double src_x = 0, src_y = 0, src_w = 0, src_h = 0;
    // Destination rectangle on the CRTC, in pixels.
    int32_t dst_x = 0, dst_y = 0;
    uint32_t dst_w = 0, dst_h = 0;
    uint32_t rotation = 1;  // DRM_MODE_ROTATE_0
    float alpha = 1.0f;     // plane alpha, 0..1
    Blend blend = Blend::Opaque;
    std::shared_ptr<FbDesc> fb;  // filled by Reader::resolve()

    bool same_state(const Layer& o) const {
        return plane_id == o.plane_id && fb_id == o.fb_id && src_x == o.src_x && src_y == o.src_y &&
               src_w == o.src_w && src_h == o.src_h && dst_x == o.dst_x && dst_y == o.dst_y && dst_w == o.dst_w &&
               dst_h == o.dst_h && rotation == o.rotation && alpha == o.alpha && blend == o.blend;
    }
};

struct Scanout {
    uint32_t width = 0;  // CRTC mode size: the size of the frames we produce
    uint32_t height = 0;
    uint32_t refresh_mhz = 0;
    std::vector<Layer> layers;  // bottom to top, cursor excluded
    CursorImage cursor;         // drawn on top of all layers when visible

    // Fingerprint of the cursor plane state; images are only re-read when it changes.
    uint64_t cursor_state = 0;

    // Keeps the reader's GEM handles open until the frame has been composited (closes them
    // when the Scanout is destroyed).
    std::vector<std::shared_ptr<void>> keepalive;
};

}  // namespace kmscap
