// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
#include <gtest/gtest.h>

#include <cstring>

#include <drm_fourcc.h>
#include <sys/mman.h>
#include <unistd.h>

#include "cpu_compose.h"
#include "pixel.h"

using namespace kmscap;

namespace {

// A linear framebuffer in a memfd, filled with (x, y, 7) as R, G, B.
std::shared_ptr<FbDesc> make_fb(uint32_t w, uint32_t h, uint32_t fourcc) {
    auto fb = std::make_shared<FbDesc>();
    fb->width = w;
    fb->height = h;
    fb->fourcc = fourcc;
    fb->modifier = DRM_FORMAT_MOD_LINEAR;
    fb->planes = 1;
    fb->pitches[0] = w * 4 + 16;  // padded rows
    const size_t size = static_cast<size_t>(fb->pitches[0]) * h;
    fb->fds[0].reset(memfd_create("test-fb", MFD_CLOEXEC));
    EXPECT_EQ(ftruncate(fb->fds[0].get(), static_cast<off_t>(size)), 0);
    auto* m = static_cast<uint8_t*>(mmap(nullptr, size, PROT_WRITE, MAP_SHARED, fb->fds[0].get(), 0));
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
            write_pixel(m + y * fb->pitches[0] + x * 4, fourcc, static_cast<uint8_t>(x), static_cast<uint8_t>(y), 7);
    munmap(m, size);
    return fb;
}

}  // namespace

TEST(CpuCompose, CropOffsetAndCursor) {
    const uint32_t W = 16, H = 8;
    Scanout s;
    s.width = W;
    s.height = H;
    Layer l;
    l.fb = make_fb(32, 16, DRM_FORMAT_XBGR8888);
    l.src_x = 10;  // show fb from (10, 4)
    l.src_y = 4;
    l.src_w = 8;
    l.src_h = 4;
    l.dst_x = 2;  // at (2, 1) on the CRTC
    l.dst_y = 1;
    l.dst_w = 8;
    l.dst_h = 4;
    s.layers.push_back(l);
    s.cursor.visible = true;
    s.cursor.x = 15;
    s.cursor.y = 7;
    s.cursor.src_w = s.cursor.src_h = 2;
    s.cursor.rgba.assign(16, 255);  // opaque white, mostly off screen

    std::vector<uint8_t> out(W * H * 4, 0x55);
    std::string err;
    ASSERT_TRUE(cpu_compose(s, -1, out.data(), W, H, W * 4, true, err)) << err;

    auto px = [&](uint32_t x, uint32_t y) { return &out[(y * W + x) * 4]; };
    // Outside the plane: black, X = 0xff.
    EXPECT_EQ(px(0, 0)[0], 0);
    EXPECT_EQ(px(0, 0)[3], 0xff);
    // Plane origin shows fb pixel (10, 4): R=10, G=4, B=7 -> bytes B,G,R,X.
    EXPECT_EQ(px(2, 1)[0], 7);
    EXPECT_EQ(px(2, 1)[1], 4);
    EXPECT_EQ(px(2, 1)[2], 10);
    // Last plane pixel (9, 4) shows fb (17, 7).
    EXPECT_EQ(px(9, 4)[2], 17);
    EXPECT_EQ(px(9, 4)[1], 7);
    // Right of the plane: black.
    EXPECT_EQ(px(10, 4)[2], 0);
    // Cursor corner pixel.
    EXPECT_EQ(px(15, 7)[0], 255);
    EXPECT_EQ(px(15, 7)[2], 255);
}

TEST(CpuCompose, SkipsTiledWithoutGpu) {
    Scanout s;
    s.width = s.height = 4;
    Layer l;
    l.fb = make_fb(4, 4, DRM_FORMAT_XRGB8888);
    l.fb->modifier = 0x0300000000000014ull;  // an NVIDIA block-linear modifier
    l.src_w = l.src_h = 4;
    l.dst_w = l.dst_h = 4;
    s.layers.push_back(l);
    std::vector<uint8_t> out(4 * 4 * 4, 0x55);
    std::string err;
    ASSERT_TRUE(cpu_compose(s, -1, out.data(), 4, 4, 16, false, err));
    EXPECT_EQ(out[0], 0);  // black, not garbage
}
