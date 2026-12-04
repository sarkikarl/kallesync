// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// GPU output buffers, checked against a plain readback of the same composited frame:
//  - tiled DMA-BUF (what a client that sets ALLOW_TILED gets): imported again with the
//    advertised modifier, stride and offset, the way a GPU consumer would, and read back;
//  - linear DMA-BUF (the default): mapped and read by the CPU, the way kmscap-client does.
// Skipped without a usable render node. KMSCAP_TEST_DEVICE=/dev/dri/renderD129 picks one.
#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <vector>

#include <drm_fourcc.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gpu.h"
#include "reader.h"

using namespace kmscap;

namespace {

constexpr uint32_t kW = 320, kH = 240;

struct Fixture {
    std::unique_ptr<Reader> reader;
    std::unique_ptr<Gpu> gpu;
    Scanout frame;
    std::vector<uint8_t> want;  // reference: composited into a texture, read back (B,G,R,X)
    std::string skip;

    Fixture() {
        SyntheticOptions o;
        o.gpu = true;
        o.width = kW;
        o.height = kH;
        o.fps = 1000;
        if (const char* d = std::getenv("KMSCAP_TEST_DEVICE")) o.device = d;
        std::string err;
        reader = make_synthetic_reader(o, err);
        if (!reader) {
            skip = "no usable GPU: " + err;
            return;
        }
        gpu = Gpu::create(reader->gpu_fd(), err);
        if (!gpu) {
            skip = "no EGL on " + reader->monitor_name() + ": " + err;
            return;
        }
        for (int i = 0; i < 200 && !reader->on_poll(false); ++i) usleep(1000);  // one fresh frame
        if (reader->sample(frame, err) != ReadStatus::Ok || reader->resolve(frame, true, err) != ReadStatus::Ok) {
            skip = "test pattern: " + err;
            return;
        }
        Gpu::Target ref;
        want.resize(static_cast<size_t>(kW) * kH * 4);
        if (!gpu->create_texture_target(kW, kH, ref, err) || !gpu->draw(frame, ref, true, err) ||
            !gpu->read_pixels(ref, want.data(), err))
            skip = "reference readback: " + err;
        gpu->destroy_target(ref);
    }
};

// The reference must really hold the pattern (else equal-but-blank frames would pass): the
// first two bars are white and yellow, bytes B,G,R.
bool reference_ok(const std::vector<uint8_t>& want) {
    const auto px = [&](uint32_t x, uint32_t y) { return &want[(static_cast<size_t>(y) * kW + x) * 4]; };
    const uint8_t* white = px(kW / 16, kH / 4);
    const uint8_t* yellow = px(3 * kW / 16, kH / 4);
    return white[0] == 255 && white[1] == 255 && white[2] == 255 && yellow[0] == 0 && yellow[1] == 255 &&
           yellow[2] == 255;
}

// Compares B,G,R of every pixel; returns the first mismatch as text, "" if equal.
std::string compare(const std::vector<uint8_t>& want, const uint8_t* got, uint32_t stride) {
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            const uint8_t* a = &want[(static_cast<size_t>(y) * kW + x) * 4];
            const uint8_t* b = got + static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4;
            if (std::memcmp(a, b, 3) != 0) {
                char m[128];
                std::snprintf(m, sizeof(m), "pixel %u,%u: want B,G,R %u,%u,%u got %u,%u,%u", x, y, a[0], a[1], a[2], b[0],
                              b[1], b[2]);
                return m;
            }
        }
    }
    return "";
}

}  // namespace

TEST(GpuOutput, TiledDmabufImportsBackUnchanged) {
    Fixture f;
    if (!f.skip.empty()) GTEST_SKIP() << f.skip;
    ASSERT_TRUE(reference_ok(f.want)) << "reference readback does not show the test pattern";
    if (!f.gpu->can_export_dmabuf()) GTEST_SKIP() << "GBM unavailable: no DMA-BUF output";

    std::string err;
    Gpu::Target tiled;
    ASSERT_TRUE(f.gpu->create_dmabuf_target(kW, kH, true, tiled, err)) << err;
    ASSERT_TRUE(f.gpu->draw(f.frame, tiled, true, err)) << err;
    std::printf("[          ] %s: output modifier 0x%016llx, stride %u\n", f.gpu->description().c_str(),
                static_cast<unsigned long long>(tiled.modifier), tiled.stride);

    // What a GPU consumer does with the BUFFERS message: import fd + modifier + stride + offset.
    Scanout s;
    s.width = kW;
    s.height = kH;
    Layer l;
    l.plane_id = 1;
    l.fb_id = 9999;
    l.src_w = kW;
    l.src_h = kH;
    l.dst_w = kW;
    l.dst_h = kH;
    auto fb = std::make_shared<FbDesc>();
    fb->width = kW;
    fb->height = kH;
    fb->fourcc = DRM_FORMAT_XRGB8888;
    fb->modifier = tiled.modifier;
    fb->planes = 1;
    fb->fds[0].reset(fcntl(tiled.fd.get(), F_DUPFD_CLOEXEC, 0));
    fb->offsets[0] = tiled.offset;
    fb->pitches[0] = tiled.stride;
    fb->fb_id = l.fb_id;
    struct stat st{};
    ASSERT_EQ(fstat(fb->fds[0].get(), &st), 0);
    fb->inode = st.st_ino;
    l.fb = fb;
    s.layers.push_back(l);

    Gpu::Target out;
    std::vector<uint8_t> got(static_cast<size_t>(kW) * kH * 4);
    ASSERT_TRUE(f.gpu->create_texture_target(kW, kH, out, err)) << err;
    ASSERT_TRUE(f.gpu->draw(s, out, false, err)) << err;
    ASSERT_TRUE(f.gpu->read_pixels(out, got.data(), err)) << err;
    EXPECT_EQ(compare(f.want, got.data(), kW * 4), "");
    f.gpu->destroy_target(out);
    f.gpu->destroy_target(tiled);
}

TEST(GpuOutput, LinearDmabufIsCpuReadable) {
    Fixture f;
    if (!f.skip.empty()) GTEST_SKIP() << f.skip;
    ASSERT_TRUE(reference_ok(f.want)) << "reference readback does not show the test pattern";
    if (!f.gpu->can_export_dmabuf()) GTEST_SKIP() << "GBM unavailable: no DMA-BUF output";

    std::string err;
    Gpu::Target lin;
    if (!f.gpu->linear_renderable()) {
        // NVIDIA: must fail cleanly so AUTO falls back to shared memory.
        EXPECT_FALSE(f.gpu->create_dmabuf_target(kW, kH, false, lin, err));
        GTEST_SKIP() << "driver cannot render into linear buffers (" << f.gpu->description() << "): " << err;
    }
    ASSERT_TRUE(f.gpu->create_dmabuf_target(kW, kH, false, lin, err)) << err;
    ASSERT_EQ(lin.modifier, DRM_FORMAT_MOD_LINEAR);
    ASSERT_TRUE(f.gpu->draw(f.frame, lin, true, err)) << err;

    void* m = mmap(nullptr, static_cast<size_t>(lin.size), PROT_READ, MAP_SHARED, lin.fd.get(), 0);
    if (m == MAP_FAILED) GTEST_SKIP() << "driver does not allow CPU mapping of DMA-BUFs: " << std::strerror(errno);
    dma_buf_sync sync{DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
    ioctl(lin.fd.get(), DMA_BUF_IOCTL_SYNC, &sync);
    EXPECT_EQ(compare(f.want, static_cast<const uint8_t*>(m) + lin.offset, lin.stride), "");
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(lin.fd.get(), DMA_BUF_IOCTL_SYNC, &sync);
    munmap(m, static_cast<size_t>(lin.size));
    f.gpu->destroy_target(lin);
}
