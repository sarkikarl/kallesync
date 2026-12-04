// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/kmsgrab.cpp (is_cursor_32bpp_format, convert_pixel_to_argb8888,
// display_ram_t::blend_cursor). Copyright (C) LizardByte and the Sunshine contributors.
// Licensed under GPL-3.0-only.
//
// CPU pixel work: format conversion to B,G,R,X, cursor blending, and the texture matrix
// that maps a plane's source rectangle, rotation and reflection onto its destination.
#pragma once

#include <array>
#include <cstdint>

#include "scanout.h"

namespace kmscap {

// True for the eight 32-bit layouts KMS cursor planes use.
bool is_cursor_32bpp_format(uint32_t fourcc);

// Converts n cursor pixels of the given format in place to R,G,B,A bytes. As in Sunshine,
// X in XRGB-style cursor formats is treated as alpha (virtio-gpu reports XRGB8888 for
// cursors that do carry alpha). Returns false for unsupported formats.
bool cursor_pixels_to_rgba(uint8_t* px, size_t n, uint32_t fourcc);

// Formats the CPU path can read from a linear framebuffer.
bool cpu_can_convert(uint32_t fourcc);
uint32_t bytes_per_pixel(uint32_t fourcc);  // 0 if unknown/multi-planar

// Converts one row of `width` pixels to B,G,R,X (X = 0xff).
void convert_row_to_bgrx(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t fourcc);

// Writes one pixel (8-bit r,g,b, opaque) in the given format. Used by the synthetic source.
void write_pixel(uint8_t* dst, uint32_t fourcc, uint8_t r, uint8_t g, uint8_t b);

// Blends a premultiplied R,G,B,A cursor over a B,G,R,X frame at the cursor's position, at its
// source size (like Sunshine's RAM path, no scaling).
void blend_cursor_bgrx(uint8_t* frame, int width, int height, int stride, const CursorImage& cursor);

// Column-major 3x3 matrix taking a point (u, v, 1) of the destination rectangle, with u and v
// in 0..1 from its top-left corner, to normalised texture coordinates in the framebuffer.
// Follows the kernel's drm_rect_rotate(): reflection is applied first, then rotation
// (counter-clockwise).
std::array<float, 9> layer_tex_matrix(double src_x, double src_y, double src_w, double src_h, uint32_t fb_w,
                                      uint32_t fb_h, uint32_t rotation);

}  // namespace kmscap
