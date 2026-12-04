// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// The mapping fallback (DMA-BUF mmap, else DRM_IOCTL_MODE_MAP_DUMB) and the DMA_BUF_IOCTL_SYNC
// bracketing follow Sunshine's display_t::update_cursor() in src/platform/linux/kmsgrab.cpp
// (https://github.com/LizardByte/Sunshine). Copyright (C) LizardByte and the Sunshine
// contributors. Licensed under GPL-3.0-only.
#include "cpu_compose.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>

#include <drm_fourcc.h>
#include <drm_mode.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <xf86drm.h>

#include "pixel.h"

namespace kmscap {

namespace {

void warn_once(std::atomic<bool>& flag, const char* what) {
    if (!flag.exchange(true)) LOG_W("CPU path: %s; that plane is not captured", what);
}
std::atomic<bool> g_warn_tiled{false}, g_warn_format{false}, g_warn_scaled{false};

}  // namespace

bool cpu_compose(const Scanout& s, int kms_fd, uint8_t* dst, uint32_t width, uint32_t height, uint32_t stride,
                 bool draw_cursor, std::string& err) {
    for (uint32_t y = 0; y < height; ++y) {
        uint32_t* row = reinterpret_cast<uint32_t*>(dst + static_cast<size_t>(y) * stride);
        std::fill(row, row + width, 0xff000000u);  // opaque black
    }

    for (const auto& l : s.layers) {
        if (!l.fb) continue;
        const FbDesc& fb = *l.fb;
        if (fb.modifier != DRM_FORMAT_MOD_LINEAR && fb.modifier != DRM_FORMAT_MOD_INVALID) {
            warn_once(g_warn_tiled, "tiled framebuffer and no GPU to detile it");
            continue;
        }
        if (!cpu_can_convert(fb.fourcc) || fb.planes != 1) {
            warn_once(g_warn_format, "framebuffer format not supported without a GPU");
            continue;
        }
        if ((l.rotation & 0x3f) != DRM_MODE_ROTATE_0 || l.src_w != l.dst_w || l.src_h != l.dst_h) {
            warn_once(g_warn_scaled, "scaled or rotated plane needs a GPU");
            continue;
        }

        const size_t map_size = static_cast<size_t>(fb.offsets[0]) + static_cast<size_t>(fb.pitches[0]) * fb.height;
        void* map = mmap(nullptr, map_size, PROT_READ, MAP_SHARED, fb.fds[0].get(), 0);
        bool dumb = false;
        if (map == MAP_FAILED && kms_fd >= 0 && fb.gem_handle0) {
            drm_mode_map_dumb md{};
            md.handle = fb.gem_handle0;
            if (drmIoctl(kms_fd, DRM_IOCTL_MODE_MAP_DUMB, &md) == 0) {
                map = mmap(nullptr, map_size, PROT_READ, MAP_SHARED, kms_fd, static_cast<off_t>(md.offset));
                dumb = true;
            }
        }
        if (map == MAP_FAILED) {
            err = std::string("cannot map framebuffer: ") + std::strerror(errno);
            return false;
        }
        dma_buf_sync sync{};
        if (!dumb) {
            sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
            ioctl(fb.fds[0].get(), DMA_BUF_IOCTL_SYNC, &sync);
        }

        // Intersect the destination with the frame and the source with the framebuffer.
        const int64_t sx = static_cast<int64_t>(l.src_x), sy = static_cast<int64_t>(l.src_y);
        const int64_t x0 = std::max<int64_t>(0, l.dst_x), y0 = std::max<int64_t>(0, l.dst_y);
        int64_t x1 = std::min<int64_t>(width, static_cast<int64_t>(l.dst_x) + l.dst_w);
        int64_t y1 = std::min<int64_t>(height, static_cast<int64_t>(l.dst_y) + l.dst_h);
        x1 = std::min<int64_t>(x1, l.dst_x + static_cast<int64_t>(fb.width) - sx);
        y1 = std::min<int64_t>(y1, l.dst_y + static_cast<int64_t>(fb.height) - sy);
        const uint32_t bpp = bytes_per_pixel(fb.fourcc);
        const auto* base = static_cast<const uint8_t*>(map) + fb.offsets[0];
        for (int64_t y = y0; y < y1; ++y) {
            const int64_t fy = sy + (y - l.dst_y);
            const int64_t fx = sx + (x0 - l.dst_x);
            if (fy < 0 || fx < 0) continue;
            convert_row_to_bgrx(base + static_cast<size_t>(fy) * fb.pitches[0] + static_cast<size_t>(fx) * bpp,
                                dst + static_cast<size_t>(y) * stride + static_cast<size_t>(x0) * 4,
                                static_cast<uint32_t>(x1 - x0), fb.fourcc);
        }

        if (!dumb) {
            sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
            ioctl(fb.fds[0].get(), DMA_BUF_IOCTL_SYNC, &sync);
        }
        munmap(map, map_size);
    }

    if (draw_cursor) blend_cursor_bgrx(dst, static_cast<int>(width), static_cast<int>(height), static_cast<int>(stride), s.cursor);
    return true;
}

}  // namespace kmscap
