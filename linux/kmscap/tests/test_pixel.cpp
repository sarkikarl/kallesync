// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
#include <gtest/gtest.h>

#include <drm_fourcc.h>
#include <drm_mode.h>

#include "pixel.h"

using namespace kmscap;

namespace {

struct Px {
    uint8_t b, g, r, x;
};

Px convert_one(uint32_t fourcc, uint8_t r, uint8_t g, uint8_t b) {
    uint8_t src[8] = {};
    write_pixel(src, fourcc, r, g, b);
    uint8_t dst[4] = {};
    convert_row_to_bgrx(src, dst, 1, fourcc);
    return {dst[0], dst[1], dst[2], dst[3]};
}

// Applies a column-major 3x3 matrix to (u, v, 1).
std::pair<double, double> apply(const std::array<float, 9>& m, double u, double v) {
    return {m[0] * u + m[3] * v + m[6], m[1] * u + m[4] * v + m[7]};
}

}  // namespace

TEST(Pixel, EveryCpuFormatConvertsToBgrx) {
    const uint32_t formats[] = {DRM_FORMAT_XRGB8888,    DRM_FORMAT_ARGB8888,    DRM_FORMAT_XBGR8888,
                                DRM_FORMAT_ABGR8888,    DRM_FORMAT_RGBX8888,    DRM_FORMAT_RGBA8888,
                                DRM_FORMAT_BGRX8888,    DRM_FORMAT_BGRA8888,    DRM_FORMAT_XRGB2101010,
                                DRM_FORMAT_ARGB2101010, DRM_FORMAT_XBGR2101010, DRM_FORMAT_ABGR2101010};
    const uint8_t colours[][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}, {0, 0, 0}, {255, 128, 0}, {12, 200, 77}};
    for (uint32_t f : formats) {
        for (const auto& c : colours) {
            const Px p = convert_one(f, c[0], c[1], c[2]);
            const int tol = bytes_per_pixel(f) == 4 && (f == DRM_FORMAT_XRGB2101010 || f == DRM_FORMAT_ARGB2101010 ||
                                                        f == DRM_FORMAT_XBGR2101010 || f == DRM_FORMAT_ABGR2101010)
                                ? 1
                                : 0;
            EXPECT_NEAR(p.r, c[0], tol) << fourcc_name(f);
            EXPECT_NEAR(p.g, c[1], tol) << fourcc_name(f);
            EXPECT_NEAR(p.b, c[2], tol) << fourcc_name(f);
            EXPECT_EQ(p.x, 0xff) << fourcc_name(f);
        }
    }
}

TEST(Pixel, Rgb565) {
    const Px p = convert_one(DRM_FORMAT_RGB565, 255, 0, 255);
    EXPECT_EQ(p.r, 255);
    EXPECT_EQ(p.g, 0);
    EXPECT_EQ(p.b, 255);
}

TEST(Pixel, XrgbIsAlreadyBgrxInMemory) {
    // DRM_FORMAT_XRGB8888 is little-endian: bytes B, G, R, X. KalleSync's frame layout.
    const uint8_t src[4] = {10, 20, 30, 0};
    uint8_t dst[4];
    convert_row_to_bgrx(src, dst, 1, DRM_FORMAT_XRGB8888);
    EXPECT_EQ(dst[0], 10);
    EXPECT_EQ(dst[1], 20);
    EXPECT_EQ(dst[2], 30);
    EXPECT_EQ(dst[3], 0xff);
}

TEST(Pixel, CursorToRgba) {
    uint8_t argb[4] = {1, 2, 3, 200};  // ARGB8888 bytes: B, G, R, A
    ASSERT_TRUE(cursor_pixels_to_rgba(argb, 1, DRM_FORMAT_ARGB8888));
    EXPECT_EQ(argb[0], 3);
    EXPECT_EQ(argb[1], 2);
    EXPECT_EQ(argb[2], 1);
    EXPECT_EQ(argb[3], 200);

    uint8_t rgba[4] = {9, 3, 2, 1};  // RGBA8888 bytes: A, B, G, R
    ASSERT_TRUE(cursor_pixels_to_rgba(rgba, 1, DRM_FORMAT_RGBA8888));
    EXPECT_EQ(rgba[0], 1);
    EXPECT_EQ(rgba[1], 2);
    EXPECT_EQ(rgba[2], 3);
    EXPECT_EQ(rgba[3], 9);

    uint8_t bad[4] = {};
    EXPECT_FALSE(cursor_pixels_to_rgba(bad, 1, DRM_FORMAT_NV12));
}

TEST(Pixel, BlendCursorPremultipliedAndClipped) {
    const int w = 4, h = 4;
    std::vector<uint8_t> frame(w * h * 4);
    for (size_t i = 0; i < frame.size(); i += 4) {
        frame[i] = 100;      // B
        frame[i + 1] = 100;  // G
        frame[i + 2] = 100;  // R
        frame[i + 3] = 255;
    }
    CursorImage c;
    c.visible = true;
    c.src_w = c.src_h = 2;
    c.x = -1;  // left column off screen
    c.y = 3;   // bottom row off screen
    c.rgba = {
        255, 0, 0, 255,   0, 255, 0, 255,   // row 0: red (off screen), green
        0, 0, 0, 0,       64, 0, 0, 128,    // row 1: off screen
    };
    blend_cursor_bgrx(frame.data(), w, h, w * 4, c);
    // Only cursor pixel (1, 0) lands, at frame (0, 3): opaque green.
    const uint8_t* p = &frame[(3 * w + 0) * 4];
    EXPECT_EQ(p[0], 0);
    EXPECT_EQ(p[1], 255);
    EXPECT_EQ(p[2], 0);
    // Neighbour untouched.
    EXPECT_EQ(frame[(3 * w + 1) * 4 + 1], 100);

    // Half-transparent premultiplied: out = c + dst * (255 - a) / 255
    CursorImage c2;
    c2.visible = true;
    c2.src_w = c2.src_h = 1;
    c2.x = 2;
    c2.y = 0;
    c2.rgba = {64, 0, 0, 128};
    blend_cursor_bgrx(frame.data(), w, h, w * 4, c2);
    const uint8_t* q = &frame[(0 * w + 2) * 4];
    EXPECT_EQ(q[2], 64 + (100 * 127 + 127) / 255);  // R
    EXPECT_EQ(q[1], (100 * 127 + 127) / 255);       // G
}

TEST(TexMatrix, IdentityAndCrop) {
    auto m = layer_tex_matrix(0, 0, 100, 50, 100, 50, DRM_MODE_ROTATE_0);
    auto [u0, v0] = apply(m, 0, 0);
    auto [u1, v1] = apply(m, 1, 1);
    EXPECT_NEAR(u0, 0, 1e-6);
    EXPECT_NEAR(v0, 0, 1e-6);
    EXPECT_NEAR(u1, 1, 1e-6);
    EXPECT_NEAR(v1, 1, 1e-6);

    // X11-style: one big framebuffer, this CRTC shows 1920x1080 starting at x=1920.
    m = layer_tex_matrix(1920, 0, 1920, 1080, 3840, 1080, DRM_MODE_ROTATE_0);
    auto [a, b] = apply(m, 0, 0);
    auto [c, d] = apply(m, 1, 1);
    EXPECT_NEAR(a, 0.5, 1e-6);
    EXPECT_NEAR(b, 0.0, 1e-6);
    EXPECT_NEAR(c, 1.0, 1e-6);
    EXPECT_NEAR(d, 1.0, 1e-6);
}

TEST(TexMatrix, RotationsFollowDrmRectRotate) {
    // drm_rect_rotate(ROTATE_90): the source's top-right corner is shown at the top-left.
    auto m = layer_tex_matrix(0, 0, 1, 1, 1, 1, DRM_MODE_ROTATE_90);
    auto p = apply(m, 0, 0);
    EXPECT_NEAR(p.first, 1, 1e-6);
    EXPECT_NEAR(p.second, 0, 1e-6);
    p = apply(m, 0, 1);  // shown bottom-left <- source top-left
    EXPECT_NEAR(p.first, 0, 1e-6);
    EXPECT_NEAR(p.second, 0, 1e-6);

    m = layer_tex_matrix(0, 0, 1, 1, 1, 1, DRM_MODE_ROTATE_180);
    p = apply(m, 0, 0);
    EXPECT_NEAR(p.first, 1, 1e-6);
    EXPECT_NEAR(p.second, 1, 1e-6);

    m = layer_tex_matrix(0, 0, 1, 1, 1, 1, DRM_MODE_ROTATE_270);
    p = apply(m, 0, 0);  // shown top-left <- source bottom-left
    EXPECT_NEAR(p.first, 0, 1e-6);
    EXPECT_NEAR(p.second, 1, 1e-6);

    m = layer_tex_matrix(0, 0, 1, 1, 1, 1, DRM_MODE_ROTATE_0 | DRM_MODE_REFLECT_X);
    p = apply(m, 0, 0);
    EXPECT_NEAR(p.first, 1, 1e-6);
    EXPECT_NEAR(p.second, 0, 1e-6);

    // Reflect first, then rotate 90: shown top-left <- reflected top-right = source top-left.
    m = layer_tex_matrix(0, 0, 1, 1, 1, 1, DRM_MODE_ROTATE_90 | DRM_MODE_REFLECT_X);
    p = apply(m, 0, 0);
    EXPECT_NEAR(p.first, 0, 1e-6);
    EXPECT_NEAR(p.second, 0, 1e-6);
}

TEST(TexMatrix, PixelCentresMapExactly) {
    // Unscaled 1:1 copy: destination pixel centre i+0.5 must hit source texel centre.
    const uint32_t w = 3840;
    auto m = layer_tex_matrix(0, 0, w, 2160, w, 2160, DRM_MODE_ROTATE_0);
    for (uint32_t i : {0u, 1u, 1919u, 3839u}) {
        auto [u, v] = apply(m, (i + 0.5) / w, 0.5 / 2160);
        EXPECT_NEAR(u * w, i + 0.5, 1e-3);
        (void)v;
    }
}
