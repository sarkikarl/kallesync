// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/kmsgrab.cpp (is_cursor_32bpp_format, convert_pixel_to_argb8888,
// display_ram_t::blend_cursor). Copyright (C) LizardByte and the Sunshine contributors.
// Licensed under GPL-3.0-only.
#include "pixel.h"

#include <algorithm>
#include <cstring>

#include <drm_fourcc.h>
#include <drm_mode.h>

namespace kmscap {

namespace {

inline uint8_t from10(uint32_t v) { return static_cast<uint8_t>((v * 255u + 511u) / 1023u); }
inline uint8_t from5(uint32_t v) { return static_cast<uint8_t>((v * 255u + 15u) / 31u); }
inline uint8_t from6(uint32_t v) { return static_cast<uint8_t>((v * 255u + 31u) / 63u); }
inline uint32_t to10(uint8_t v) { return (static_cast<uint32_t>(v) * 1023u + 127u) / 255u; }

inline uint32_t load32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;  // little-endian host (x86-64, aarch64)
}
inline void store32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }

}  // namespace

// From Sunshine.
bool is_cursor_32bpp_format(uint32_t fmt) {
    return fmt == DRM_FORMAT_XRGB8888 || fmt == DRM_FORMAT_XBGR8888 || fmt == DRM_FORMAT_RGBX8888 ||
           fmt == DRM_FORMAT_BGRX8888 || fmt == DRM_FORMAT_ARGB8888 || fmt == DRM_FORMAT_ABGR8888 ||
           fmt == DRM_FORMAT_RGBA8888 || fmt == DRM_FORMAT_BGRA8888;
}

// Sunshine's convert_pixel_to_argb8888(p, fmt, x_is_alpha = true), writing R,G,B,A instead of
// B,G,R,A so the result can be uploaded as a GL_RGBA texture.
bool cursor_pixels_to_rgba(uint8_t* px, size_t n, uint32_t fmt) {
    for (size_t i = 0; i < n; ++i, px += 4) {
        const uint8_t c0 = px[0], c1 = px[1], c2 = px[2], c3 = px[3];
        uint8_t r, g, b, a;
        switch (fmt) {
            case DRM_FORMAT_XRGB8888:
            case DRM_FORMAT_ARGB8888: b = c0; g = c1; r = c2; a = c3; break;
            case DRM_FORMAT_XBGR8888:
            case DRM_FORMAT_ABGR8888: r = c0; g = c1; b = c2; a = c3; break;
            case DRM_FORMAT_RGBX8888:
            case DRM_FORMAT_RGBA8888: a = c0; b = c1; g = c2; r = c3; break;
            case DRM_FORMAT_BGRX8888:
            case DRM_FORMAT_BGRA8888: a = c0; r = c1; g = c2; b = c3; break;
            default: return false;
        }
        px[0] = r;
        px[1] = g;
        px[2] = b;
        px[3] = a;
    }
    return true;
}

uint32_t bytes_per_pixel(uint32_t f) {
    switch (f) {
        case DRM_FORMAT_XRGB8888: case DRM_FORMAT_ARGB8888: case DRM_FORMAT_XBGR8888: case DRM_FORMAT_ABGR8888:
        case DRM_FORMAT_RGBX8888: case DRM_FORMAT_RGBA8888: case DRM_FORMAT_BGRX8888: case DRM_FORMAT_BGRA8888:
        case DRM_FORMAT_XRGB2101010: case DRM_FORMAT_ARGB2101010: case DRM_FORMAT_XBGR2101010:
        case DRM_FORMAT_ABGR2101010:
            return 4;
        case DRM_FORMAT_RGB565:
            return 2;
        default:
            return 0;
    }
}

bool cpu_can_convert(uint32_t f) { return bytes_per_pixel(f) != 0; }

void convert_row_to_bgrx(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t f) {
    switch (f) {
        case DRM_FORMAT_XRGB8888:
        case DRM_FORMAT_ARGB8888:
            // Already B,G,R,X in memory.
            for (uint32_t x = 0; x < width; ++x) store32(dst + 4 * x, load32(src + 4 * x) | 0xff000000u);
            return;
        default:
            break;
    }
    for (uint32_t x = 0; x < width; ++x, dst += 4) {
        uint8_t r = 0, g = 0, b = 0;
        switch (f) {
            case DRM_FORMAT_XBGR8888:
            case DRM_FORMAT_ABGR8888: r = src[4 * x]; g = src[4 * x + 1]; b = src[4 * x + 2]; break;
            case DRM_FORMAT_RGBX8888:
            case DRM_FORMAT_RGBA8888: b = src[4 * x + 1]; g = src[4 * x + 2]; r = src[4 * x + 3]; break;
            case DRM_FORMAT_BGRX8888:
            case DRM_FORMAT_BGRA8888: r = src[4 * x + 1]; g = src[4 * x + 2]; b = src[4 * x + 3]; break;
            case DRM_FORMAT_XRGB2101010:
            case DRM_FORMAT_ARGB2101010: {
                const uint32_t v = load32(src + 4 * x);
                b = from10(v & 0x3ff); g = from10((v >> 10) & 0x3ff); r = from10((v >> 20) & 0x3ff);
                break;
            }
            case DRM_FORMAT_XBGR2101010:
            case DRM_FORMAT_ABGR2101010: {
                const uint32_t v = load32(src + 4 * x);
                r = from10(v & 0x3ff); g = from10((v >> 10) & 0x3ff); b = from10((v >> 20) & 0x3ff);
                break;
            }
            case DRM_FORMAT_RGB565: {
                const uint32_t v = static_cast<uint32_t>(src[2 * x]) | (static_cast<uint32_t>(src[2 * x + 1]) << 8);
                r = from5(v >> 11); g = from6((v >> 5) & 0x3f); b = from5(v & 0x1f);
                break;
            }
            default: break;
        }
        dst[0] = b;
        dst[1] = g;
        dst[2] = r;
        dst[3] = 0xff;
    }
}

void write_pixel(uint8_t* d, uint32_t f, uint8_t r, uint8_t g, uint8_t b) {
    switch (f) {
        case DRM_FORMAT_XRGB8888: case DRM_FORMAT_ARGB8888: d[0] = b; d[1] = g; d[2] = r; d[3] = 0xff; break;
        case DRM_FORMAT_XBGR8888: case DRM_FORMAT_ABGR8888: d[0] = r; d[1] = g; d[2] = b; d[3] = 0xff; break;
        case DRM_FORMAT_RGBX8888: case DRM_FORMAT_RGBA8888: d[0] = 0xff; d[1] = b; d[2] = g; d[3] = r; break;
        case DRM_FORMAT_BGRX8888: case DRM_FORMAT_BGRA8888: d[0] = 0xff; d[1] = r; d[2] = g; d[3] = b; break;
        case DRM_FORMAT_XRGB2101010: case DRM_FORMAT_ARGB2101010:
            store32(d, (3u << 30) | (to10(r) << 20) | (to10(g) << 10) | to10(b));
            break;
        case DRM_FORMAT_XBGR2101010: case DRM_FORMAT_ABGR2101010:
            store32(d, (3u << 30) | (to10(b) << 20) | (to10(g) << 10) | to10(r));
            break;
        case DRM_FORMAT_RGB565: {
            const uint32_t v = ((static_cast<uint32_t>(r) * 31u + 127u) / 255u << 11) |
                               ((static_cast<uint32_t>(g) * 63u + 127u) / 255u << 5) |
                               ((static_cast<uint32_t>(b) * 31u + 127u) / 255u);
            d[0] = static_cast<uint8_t>(v & 0xff);
            d[1] = static_cast<uint8_t>(v >> 8);
            break;
        }
        default: break;
    }
}

// Sunshine's display_ram_t::blend_cursor(), for R,G,B,A cursor pixels over a B,G,R,X frame.
// Same clipping and the same premultiplied blend: out = cursor + frame * (255 - a) / 255.
void blend_cursor_bgrx(uint8_t* frame, int width, int height, int stride, const CursorImage& c) {
    if (!c.visible || c.src_w == 0 || c.src_h == 0) return;
    const int32_t cw = static_cast<int32_t>(c.src_w);
    const int32_t ch = static_cast<int32_t>(c.src_h);

    // First visible frame pixel and the matching offset into the cursor image.
    const int32_t x0 = std::max<int32_t>(0, c.x);
    const int32_t y0 = std::max<int32_t>(0, c.y);
    const int32_t dx = x0 - c.x;
    const int32_t dy = y0 - c.y;
    const int32_t w = std::min<int32_t>(cw - dx, width - x0);
    const int32_t h = std::min<int32_t>(ch - dy, height - y0);
    if (w <= 0 || h <= 0) return;

    for (int32_t y = 0; y < h; ++y) {
        const uint8_t* s = c.rgba.data() + (static_cast<size_t>(y + dy) * c.src_w + static_cast<size_t>(dx)) * 4;
        uint8_t* d = frame + static_cast<size_t>(y + y0) * static_cast<size_t>(stride) + static_cast<size_t>(x0) * 4;
        for (int32_t x = 0; x < w; ++x, s += 4, d += 4) {
            const uint32_t a = s[3];
            if (a == 0 && s[0] == 0 && s[1] == 0 && s[2] == 0) continue;
            if (a == 255) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
            } else {
                const uint32_t inv = 255 - a;
                d[0] = static_cast<uint8_t>(std::min<uint32_t>(255, s[2] + (d[0] * inv + 127) / 255));
                d[1] = static_cast<uint8_t>(std::min<uint32_t>(255, s[1] + (d[1] * inv + 127) / 255));
                d[2] = static_cast<uint8_t>(std::min<uint32_t>(255, s[0] + (d[2] * inv + 127) / 255));
            }
        }
    }
}

std::array<float, 9> layer_tex_matrix(double src_x, double src_y, double src_w, double src_h, uint32_t fb_w,
                                      uint32_t fb_h, uint32_t rotation) {
    // (s, t) = a*u + b*v + c, d*u + e*v + f : destination -> unrotated source, both 0..1.
    double a = 1, b = 0, c = 0, d = 0, e = 1, f = 0;
    switch (rotation & DRM_MODE_ROTATE_MASK) {
        case DRM_MODE_ROTATE_90:  // shown = source turned 90 degrees counter-clockwise
            a = 0; b = -1; c = 1;  // s = 1 - v
            d = 1; e = 0; f = 0;   // t = u
            break;
        case DRM_MODE_ROTATE_180:
            a = -1; b = 0; c = 1;
            d = 0; e = -1; f = 1;
            break;
        case DRM_MODE_ROTATE_270:
            a = 0; b = 1; c = 0;   // s = v
            d = -1; e = 0; f = 1;  // t = 1 - u
            break;
        default:
            break;
    }
    // Reflection happens before rotation, so it is undone after it.
    if (rotation & DRM_MODE_REFLECT_X) { a = -a; b = -b; c = 1 - c; }
    if (rotation & DRM_MODE_REFLECT_Y) { d = -d; e = -e; f = 1 - f; }

    const double sx = src_w / fb_w, ox = src_x / fb_w;
    const double sy = src_h / fb_h, oy = src_y / fb_h;
    // Column-major for glUniformMatrix3fv.
    return {static_cast<float>(a * sx), static_cast<float>(d * sy), 0.0f,
            static_cast<float>(b * sx), static_cast<float>(e * sy), 0.0f,
            static_cast<float>(c * sx + ox), static_cast<float>(f * sy + oy), 1.0f};
}

}  // namespace kmscap
