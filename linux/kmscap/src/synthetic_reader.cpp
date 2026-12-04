// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// A fake monitor for testing without KMS access (no CAP_SYS_ADMIN, CI, a client author's
// laptop). It produces the documented test pattern below and feeds it through exactly the
// same compositing and transport code as real captures:
//   - cpu mode: linear framebuffers in memfds, composited by the CPU path;
//   - gpu mode: framebuffers allocated by the GPU with its preferred (tiled, often
//     compressed) modifier, imported through EGL like a real scanout buffer.
//
// Pattern (see PROTOCOL.md, "Test pattern"), for a W x H frame:
//   rows [0, 3H/4): 8 vertical bars of width W/8, left to right:
//       white, yellow, cyan, green, magenta, red, blue, black
//   rows [3H/4, H): grey (64,64,64) with a white box (W/16 x H/8) moving right by 8 px/frame
//   cursor: 32x32, opaque orange (255,128,0) square inset 4 px, with a 50% white
//       premultiplied border; it moves along the grey band.
#include <cerrno>
#include <cmath>
#include <cstring>

#include <dirent.h>
#include <drm_fourcc.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "gpu.h"
#include "pixel.h"
#include "reader.h"

namespace kmscap {

namespace {

struct Bar {
    uint8_t r, g, b;
};
constexpr Bar kBars[8] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
                          {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0}};

constexpr int kBuffers = 3;

class SyntheticReader final : public Reader {
public:
    bool init(const SyntheticOptions& o, std::string& err);
    ~SyntheticReader() override;

    std::string monitor_name() const override { return "synthetic:TEST-1"; }
    std::string short_name() const override { return "TEST-1"; }
    int gpu_fd() const override { return opt_.gpu ? render_fd_.get() : -1; }
    int kms_fd() const override { return -1; }
    bool synthetic() const override { return true; }

    int poll_fd() const override { return -1; }
    int timeout_ms() const override {
        const int64_t left = next_ - monotonic_ns();
        return left <= 0 ? 0 : static_cast<int>((left + 999'999) / 1'000'000);
    }
    std::optional<Tick> on_poll(bool readable) override;
    ReadStatus sample(Scanout& s, std::string& err) override;
    ReadStatus resolve(Scanout& s, bool want_cursor, std::string& err) override;

private:
    bool alloc(uint32_t w, uint32_t h, std::string& err);
    void free_buffers();
    void draw(int idx);
    void cursor_pos(int32_t& x, int32_t& y) const;

    SyntheticOptions opt_;
    Fd render_fd_;
    std::unique_ptr<Gpu> gpu_;
    Gpu::SourceBuffer gbufs_[kBuffers];
    struct CpuBuf {
        Fd fd;
        uint8_t* map = nullptr;
        size_t size = 0;
        uint32_t stride = 0;
    } cbufs_[kBuffers];

    uint32_t w_ = 0, h_ = 0;
    bool big_ = true;
    int64_t period_ = 16'666'667;
    int64_t next_ = 0;
    int64_t last_resize_ = 0;
    uint64_t seq_ = 0;
    uint64_t frame_ = 0;
    int cur_ = 0;
    uint32_t generation_ = 0;  // bumps when buffers are reallocated (fb ids change)
    CursorImage cursor_;
};

bool SyntheticReader::init(const SyntheticOptions& o, std::string& err) {
    opt_ = o;
    if (!opt_.fourcc) opt_.fourcc = DRM_FORMAT_XRGB8888;
    if (opt_.fps == 0) opt_.fps = 60;
    period_ = 1'000'000'000LL / opt_.fps;

    if (opt_.gpu) {
        std::string dev = opt_.device;
        if (dev.empty()) {
            // First render node.
            for (int i = 128; i < 192 && dev.empty(); ++i) {
                const std::string p = "/dev/dri/renderD" + std::to_string(i);
                if (access(p.c_str(), R_OK | W_OK) == 0) dev = p;
            }
        }
        render_fd_.reset(open(dev.c_str(), O_RDWR | O_CLOEXEC));
        if (!render_fd_.valid()) {
            err = "cannot open render node '" + dev + "': " + std::strerror(errno);
            return false;
        }
        gpu_ = Gpu::create(render_fd_.get(), err);
        if (!gpu_) return false;
        LOG_I("test pattern on GPU %s (%s)", dev.c_str(), gpu_->description().c_str());
    } else if (!cpu_can_convert(opt_.fourcc)) {
        err = "the CPU test pattern does not support format " + fourcc_name(opt_.fourcc);
        return false;
    }

    // Cursor image: premultiplied R,G,B,A.
    cursor_.src_w = cursor_.src_h = cursor_.dst_w = cursor_.dst_h = 32;
    cursor_.rgba.assign(32 * 32 * 4, 0);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            uint8_t* p = &cursor_.rgba[static_cast<size_t>(y * 32 + x) * 4];
            const bool inner = x >= 4 && x < 28 && y >= 4 && y < 28;
            const bool ring = x >= 2 && x < 30 && y >= 2 && y < 30;
            if (inner) { p[0] = 255; p[1] = 128; p[2] = 0; p[3] = 255; }
            else if (ring) { p[0] = 128; p[1] = 128; p[2] = 128; p[3] = 128; }
        }
    }
    cursor_.visible = true;
    cursor_.serial = 1;

    if (!alloc(opt_.width, opt_.height, err)) return false;
    next_ = monotonic_ns() + period_;
    last_resize_ = monotonic_ns();
    return true;
}

SyntheticReader::~SyntheticReader() { free_buffers(); }

void SyntheticReader::free_buffers() {
    for (int i = 0; i < kBuffers; ++i) {
        if (gpu_) gpu_->destroy_source_buffer(gbufs_[i]);
        if (cbufs_[i].map) munmap(cbufs_[i].map, cbufs_[i].size);
        cbufs_[i] = CpuBuf{};
    }
}

bool SyntheticReader::alloc(uint32_t w, uint32_t h, std::string& err) {
    free_buffers();
    w_ = w;
    h_ = h;
    ++generation_;
    for (int i = 0; i < kBuffers; ++i) {
        if (gpu_) {
            if (!gpu_->create_source_buffer(w, h, opt_.fourcc, gbufs_[i], err)) return false;
        } else {
            CpuBuf& b = cbufs_[i];
            b.stride = w * bytes_per_pixel(opt_.fourcc);
            b.size = static_cast<size_t>(b.stride) * h;
            b.fd.reset(memfd_create("kmscap-test-fb", MFD_CLOEXEC));
            if (!b.fd.valid() || ftruncate(b.fd.get(), static_cast<off_t>(b.size)) != 0) {
                err = std::string("memfd: ") + std::strerror(errno);
                return false;
            }
            void* m = mmap(nullptr, b.size, PROT_READ | PROT_WRITE, MAP_SHARED, b.fd.get(), 0);
            if (m == MAP_FAILED) {
                err = std::string("mmap: ") + std::strerror(errno);
                return false;
            }
            b.map = static_cast<uint8_t*>(m);
        }
    }
    if (gpu_) {
        LOG_I("test pattern %ux%u %s, modifier %s, %d plane(s)", w, h, fourcc_name(opt_.fourcc).c_str(),
              modifier_name(gbufs_[0].modifier).c_str(), gbufs_[0].planes);
    } else {
        LOG_I("test pattern %ux%u %s, linear (CPU)", w, h, fourcc_name(opt_.fourcc).c_str());
    }
    return true;
}

void SyntheticReader::cursor_pos(int32_t& x, int32_t& y) const {
    const double t = static_cast<double>(frame_) * 0.03;
    x = static_cast<int32_t>(w_ / 2) + static_cast<int32_t>(std::lround(std::sin(t) * (w_ * 0.4)));
    y = static_cast<int32_t>(h_ * 7 / 8) - 16;
}

void SyntheticReader::draw(int idx) {
    const uint32_t band = h_ * 3 / 4;
    const uint32_t box_w = std::max<uint32_t>(8, w_ / 16), box_h = std::max<uint32_t>(4, h_ / 8);
    const uint32_t box_x = static_cast<uint32_t>((frame_ * 8) % (w_ > box_w ? w_ - box_w : 1));
    const uint32_t box_y = band + (h_ - band - box_h) / 2;

    if (gpu_) {
        std::vector<Gpu::Rect> rects;
        for (int i = 0; i < 8; ++i) {
            const int32_t x0 = static_cast<int32_t>(w_ * static_cast<uint32_t>(i) / 8);
            const int32_t x1 = static_cast<int32_t>(w_ * static_cast<uint32_t>(i + 1) / 8);
            rects.push_back({x0, 0, x1 - x0, static_cast<int32_t>(band), kBars[i].r, kBars[i].g, kBars[i].b});
        }
        rects.push_back({0, static_cast<int32_t>(band), static_cast<int32_t>(w_), static_cast<int32_t>(h_ - band), 64, 64, 64});
        rects.push_back({static_cast<int32_t>(box_x), static_cast<int32_t>(box_y), static_cast<int32_t>(box_w),
                         static_cast<int32_t>(box_h), 255, 255, 255});
        gpu_->fill_rects(gbufs_[idx], rects);
        return;
    }

    CpuBuf& b = cbufs_[idx];
    const uint32_t bpp = bytes_per_pixel(opt_.fourcc);
    for (uint32_t y = 0; y < h_; ++y) {
        uint8_t* row = b.map + static_cast<size_t>(y) * b.stride;
        for (uint32_t x = 0; x < w_; ++x) {
            uint8_t r, g, bl;
            if (y < band) {
                const Bar& c = kBars[std::min<uint32_t>(7, x * 8 / w_)];
                r = c.r; g = c.g; bl = c.b;
            } else if (x >= box_x && x < box_x + box_w && y >= box_y && y < box_y + box_h) {
                r = g = bl = 255;
            } else {
                r = g = bl = 64;
            }
            write_pixel(row + static_cast<size_t>(x) * bpp, opt_.fourcc, r, g, bl);
        }
    }
}

std::optional<Tick> SyntheticReader::on_poll(bool) {
    const int64_t now = monotonic_ns();
    if (now < next_) return std::nullopt;
    // Woken late: like the KMS reader with a late vblank event, take the latest deadline that
    // has passed and count the ones before it as missed (missed = vblanks before this tick).
    const int64_t late = (now - next_) / period_;
    Tick t;
    t.missed = static_cast<uint32_t>(late);
    seq_ += static_cast<uint64_t>(late);
    next_ += late * period_;
    t.ns = next_;  // the "vblank" was at the deadline; waking after it counts as latency
    t.seq = ++seq_;
    t.timer = false;
    next_ += period_;

    if (opt_.resize_every_s > 0 && now - last_resize_ > static_cast<int64_t>(opt_.resize_every_s * 1e9)) {
        big_ = !big_;
        const uint32_t w = big_ ? opt_.width : (opt_.width * 3 / 4) & ~7u;
        const uint32_t h = big_ ? opt_.height : (opt_.height * 3 / 4) & ~7u;
        std::string err;
        if (!alloc(w, h, err)) LOG_E("test pattern resize failed: %s", err.c_str());
        last_resize_ = now;
    }

    ++frame_;
    cur_ = (cur_ + 1) % kBuffers;
    draw(cur_);
    return t;
}

ReadStatus SyntheticReader::sample(Scanout& s, std::string&) {
    s.width = w_;
    s.height = h_;
    s.refresh_mhz = opt_.fps * 1000;
    s.layers.clear();
    Layer l;
    l.plane_id = 1;
    l.fb_id = 100 + generation_ * kBuffers + static_cast<uint32_t>(cur_);
    l.src_w = w_;
    l.src_h = h_;
    l.dst_w = w_;
    l.dst_h = h_;
    s.layers.push_back(l);
    int32_t x, y;
    cursor_pos(x, y);
    s.cursor_state = (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y);
    return ReadStatus::Ok;
}

ReadStatus SyntheticReader::resolve(Scanout& s, bool want_cursor, std::string& err) {
    for (auto& l : s.layers) {
        auto d = std::make_shared<FbDesc>();
        d->width = w_;
        d->height = h_;
        d->fourcc = opt_.fourcc;
        d->fb_id = l.fb_id;
        if (gpu_) {
            const auto& b = gbufs_[cur_];
            d->modifier = b.modifier;
            d->planes = b.planes;
            for (int i = 0; i < b.planes; ++i) {
                d->fds[static_cast<size_t>(i)].reset(fcntl(b.fds[static_cast<size_t>(i)].get(), F_DUPFD_CLOEXEC, 0));
                d->offsets[static_cast<size_t>(i)] = b.offsets[static_cast<size_t>(i)];
                d->pitches[static_cast<size_t>(i)] = b.pitches[static_cast<size_t>(i)];
            }
        } else {
            const auto& b = cbufs_[cur_];
            d->modifier = DRM_FORMAT_MOD_LINEAR;
            d->planes = 1;
            d->fds[0].reset(fcntl(b.fd.get(), F_DUPFD_CLOEXEC, 0));
            d->pitches[0] = b.stride;
        }
        if (!d->fds[0].valid()) {
            err = std::string("dup: ") + std::strerror(errno);
            return ReadStatus::Transient;
        }
        struct stat st{};
        if (fstat(d->fds[0].get(), &st) == 0) d->inode = st.st_ino;
        l.fb = std::move(d);
    }
    if (want_cursor) {
        s.cursor = cursor_;
        cursor_pos(s.cursor.x, s.cursor.y);
    } else {
        s.cursor.visible = false;
    }
    return ReadStatus::Ok;
}

}  // namespace

std::unique_ptr<Reader> make_synthetic_reader(const SyntheticOptions& o, std::string& err) {
    auto r = std::make_unique<SyntheticReader>();
    if (!r->init(o, err)) return nullptr;
    return r;
}

}  // namespace kmscap
