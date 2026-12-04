// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
#include "stream.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include <drm_fourcc.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cpu_compose.h"
#include "kmscap_protocol.h"

namespace kmscap {

namespace {
constexpr int64_t kRetryNs = 1'000'000'000;
constexpr int kMaxConsecutiveErrors = 30;
}  // namespace

Stream::Stream(Outbox& out, const ServerConfig& cfg, const StartParams& p) : out_(out), cfg_(cfg), p_(p) {}

Stream::~Stream() { teardown(); }

void Stream::send_event(uint32_t code, const std::string& msg) {
    kmscap_event e{};
    kmscap_init_header(&e.h, KMSCAP_MSG_EVENT, sizeof(e));
    e.code = code;
    copy_str(e.monitor, reader_ ? reader_->short_name() : target_monitor_);
    copy_str(e.message, msg);
    out_.send(&e, sizeof(e));
}

void Stream::send_error(uint32_t code, const std::string& msg) {
    kmscap_error e{};
    kmscap_init_header(&e.h, KMSCAP_MSG_ERROR, sizeof(e));
    e.code = code;
    copy_str(e.message, msg);
    out_.send(&e, sizeof(e));
}

bool Stream::start(uint32_t& code, std::string& err) {
    if (!setup(code, err)) return false;

    kmscap_started st{};
    kmscap_init_header(&st.h, KMSCAP_MSG_STARTED, sizeof(st));
    copy_str(st.monitor, reader_->short_name());
    st.transport = transport_;
    st.buffer_count = p_.buffers;
    if (!out_.send(&st, sizeof(st))) return false;

    if (off_) {
        send_event(KMSCAP_EVENT_MONITOR_LOST, "monitor is off; frames start when it comes on");
        return true;
    }
    return send_buffers();
}

bool Stream::setup(uint32_t& code, std::string& err) {
    teardown();

    if (cfg_.synthetic) {
        reader_ = make_synthetic_reader(cfg_.synth, err);
        if (!reader_) {
            code = KMSCAP_ERR_INTERNAL;
            return false;
        }
    } else {
        const auto monitors = enumerate_monitors();
        const std::string& want = target_monitor_.empty() ? p_.monitor : target_monitor_;
        auto m = select_monitor(monitors, want, err);
        if (!m) {
            code = KMSCAP_ERR_NO_MONITOR;
            return false;
        }
        bool permission = false;
        reader_ = make_kms_reader(*m, err, &permission);
        if (!reader_) {
            code = permission ? KMSCAP_ERR_PERMISSION : KMSCAP_ERR_INTERNAL;
            return false;
        }
    }
    target_monitor_ = reader_->monitor_name();

    if (reader_->gpu_fd() >= 0) {
        std::string gerr;
        gpu_ = Gpu::create(reader_->gpu_fd(), gerr);
        if (gpu_) {
            LOG_I("%s: GPU %s, DMA-BUF export %s", target_monitor_.c_str(), gpu_->description().c_str(),
                  gpu_->can_export_dmabuf() ? "yes" : "no");
        } else {
            LOG_W("%s: no usable EGL (%s); using the CPU path (linear framebuffers only)", target_monitor_.c_str(),
                  gerr.c_str());
        }
    } else {
        LOG_I("%s: no render node; using the CPU path (linear framebuffers only)", target_monitor_.c_str());
    }

    // Transport: fixed on the first setup, kept after that.
    if (transport_ == 0) {
        const bool dmabuf_ok = gpu_ && gpu_->can_export_dmabuf();
        if (p_.transport == KMSCAP_TRANSPORT_DMABUF && !dmabuf_ok) {
            code = KMSCAP_ERR_TRANSPORT_UNAVAILABLE;
            err = gpu_ ? "this GPU cannot export DMA-BUFs (GBM unavailable); use SHM" : "no usable GPU for DMA-BUF output; use SHM";
            teardown();
            return false;
        }
        if (p_.transport != KMSCAP_TRANSPORT_AUTO) transport_ = p_.transport;
        else transport_ = dmabuf_ok ? KMSCAP_TRANSPORT_DMABUF : KMSCAP_TRANSPORT_SHM;
    } else if (transport_ == KMSCAP_TRANSPORT_DMABUF && !(gpu_ && gpu_->can_export_dmabuf())) {
        code = KMSCAP_ERR_TRANSPORT_UNAVAILABLE;
        err = "the monitor's GPU cannot export DMA-BUFs any more";
        teardown();
        return false;
    }

    Scanout s;
    const ReadStatus st = reader_->sample(s, err);
    if (st == ReadStatus::Off) {
        off_ = true;
        return true;
    }
    if (st != ReadStatus::Ok) {
        code = st == ReadStatus::Fatal ? KMSCAP_ERR_PERMISSION : KMSCAP_ERR_INTERNAL;
        if (err.empty()) err = "cannot read the monitor's planes";
        teardown();
        return false;
    }
    if (!alloc_buffers(s.width, s.height, err)) {
        // AUTO picked DMA-BUF but this GPU cannot provide the layout: fall back to shared memory.
        bool ok = false;
        if (transport_ == KMSCAP_TRANSPORT_DMABUF && p_.transport == KMSCAP_TRANSPORT_AUTO) {
            LOG_I("%s: no DMA-BUF output (%s); using shared memory", target_monitor_.c_str(), err.c_str());
            transport_ = KMSCAP_TRANSPORT_SHM;
            err.clear();
            ok = alloc_buffers(s.width, s.height, err);
        }
        if (!ok) {
            code = KMSCAP_ERR_TRANSPORT_UNAVAILABLE;
            teardown();
            return false;
        }
    }
    refresh_mhz_ = s.refresh_mhz;
    probe_source(s);
    return true;
}

// Reads the bottom plane's framebuffer format once, so BUFFERS can report it.
void Stream::probe_source(Scanout& s) {
    std::string err;
    if (reader_->resolve(s, false, err) == ReadStatus::Ok && !s.layers.empty() && s.layers[0].fb) {
        source_fourcc_ = s.layers[0].fb->fourcc;
        source_modifier_ = s.layers[0].fb->modifier;
    }
}

void Stream::teardown() {
    free_buffers();
    if (gpu_ && readback_.fbo) gpu_->destroy_target(readback_);
    gpu_.reset();
    reader_.reset();
    have_seen_ = false;
    owed_new_ = owed_blocked_ = false;
    off_ = false;
}

void Stream::free_buffers() {
    for (auto& b : bufs_) {
        if (gpu_ && b.target.fbo) gpu_->destroy_target(b.target);
        if (b.map) munmap(b.map, b.size);
    }
    bufs_.clear();
    if (gpu_ && readback_.fbo) gpu_->destroy_target(readback_);
    readback_ = Gpu::Target{};
}

bool Stream::alloc_buffers(uint32_t w, uint32_t h, std::string& err) {
    free_buffers();
    if (w == 0 || h == 0) {
        err = "monitor has no size";
        return false;
    }
    bufs_.resize(p_.buffers);
    if (transport_ == KMSCAP_TRANSPORT_DMABUF) {
        const bool tiled = p_.flags & KMSCAP_START_ALLOW_TILED;
        for (auto& b : bufs_) {
            if (!gpu_->create_dmabuf_target(w, h, tiled, b.target, err)) {
                free_buffers();
                return false;
            }
        }
    } else {
        const size_t size = static_cast<size_t>(w) * h * 4;
        for (auto& b : bufs_) {
            b.memfd.reset(memfd_create("kmscap-frame", MFD_CLOEXEC | MFD_ALLOW_SEALING));
            if (!b.memfd.valid() || ftruncate(b.memfd.get(), static_cast<off_t>(size)) != 0) {
                err = std::string("cannot create shared memory: ") + std::strerror(errno);
                free_buffers();
                return false;
            }
            // Fixed size, so a client's mapping can never fault.
            fcntl(b.memfd.get(), F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL);
            void* m = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, b.memfd.get(), 0);
            if (m == MAP_FAILED) {
                err = std::string("cannot map shared memory: ") + std::strerror(errno);
                free_buffers();
                return false;
            }
            b.map = static_cast<uint8_t*>(m);
            b.size = size;
        }
        if (gpu_ && !gpu_->create_texture_target(w, h, readback_, err)) {
            free_buffers();
            return false;
        }
    }
    width_ = w;
    height_ = h;
    ++generation_;
    owed_ = true;  // the first frame of a generation is always sent
    LOG_I("%s: %u %s buffers %ux%u (generation %u)%s", target_monitor_.c_str(), p_.buffers,
          transport_ == KMSCAP_TRANSPORT_DMABUF ? "DMA-BUF" : "shared-memory", w, h, generation_,
          gpu_ ? "" : ", CPU path");
    return true;
}

bool Stream::send_buffers() {
    kmscap_buffers m{};
    kmscap_init_header(&m.h, KMSCAP_MSG_BUFFERS, sizeof(m));
    m.generation = generation_;
    m.transport = transport_;
    m.count = static_cast<uint32_t>(bufs_.size());
    m.width = width_;
    m.height = height_;
    m.fourcc = KMSCAP_FOURCC_XRGB8888;
    m.refresh_mhz = refresh_mhz_;
    m.source_fourcc = source_fourcc_;
    m.source_modifier = source_modifier_;
    copy_str(m.monitor, reader_->short_name());
    if (reader_->hdr()) m.flags |= KMSCAP_BUFFERS_SOURCE_HDR;
    if (!gpu_) m.flags |= KMSCAP_BUFFERS_CPU_PATH;
    if (reader_->synthetic()) m.flags |= KMSCAP_BUFFERS_SYNTHETIC;
    struct stat st{};
    if (gpu_ && reader_->gpu_fd() >= 0 && fstat(reader_->gpu_fd(), &st) == 0) m.device = st.st_rdev;

    int fds[KMSCAP_MAX_BUFFERS];
    for (size_t i = 0; i < bufs_.size(); ++i) {
        const Buffer& b = bufs_[i];
        if (transport_ == KMSCAP_TRANSPORT_DMABUF) {
            fds[i] = b.target.fd.get();
            m.stride = b.target.stride;
            m.offset = b.target.offset;
            m.modifier = b.target.modifier;
            m.size = b.target.size;
        } else {
            fds[i] = b.memfd.get();
            m.stride = width_ * 4;
            m.offset = 0;
            m.modifier = KMSCAP_MOD_LINEAR;
            m.size = b.size;
        }
    }
    if (reader_->hdr())
        send_event(KMSCAP_EVENT_WARNING, "monitor is in HDR (PQ) mode: values are passed through, not tone-mapped");
    return out_.send(&m, sizeof(m), fds, static_cast<int>(bufs_.size()));
}

int Stream::poll_fd() const { return (!waiting_ && reader_) ? reader_->poll_fd() : -1; }

int Stream::timeout_ms() const {
    if (failed_) return -1;
    if (waiting_ || !reader_) {
        const int64_t left = retry_at_ - monotonic_ns();
        return left <= 0 ? 0 : static_cast<int>((left + 999'999) / 1'000'000);
    }
    return reader_->timeout_ms();
}

void Stream::hotplug() {
    if (failed_) return;
    if (waiting_) {
        retry_at_ = 0;  // look again now
        return;
    }
    // The monitor may have moved to another CRTC, or been unplugged: set up again.
    if (!cfg_.synthetic) lose("monitor configuration changed (hotplug)", true);
}

void Stream::lose(const std::string& why, bool restart_reader) {
    LOG_I("%s: %s", target_monitor_.c_str(), why.c_str());
    if (restart_reader) teardown();
    waiting_ = true;
    retry_at_ = 0;  // try at once; then once a second
    lost_reported_ = false;
    try_restore();
    if (waiting_ && !failed_) {
        send_event(KMSCAP_EVENT_MONITOR_LOST, why);
        lost_reported_ = true;
    }
}

void Stream::try_restore() {
    uint32_t code = 0;
    std::string err;
    if (setup(code, err)) {
        waiting_ = false;
        if (off_) {  // reader works but the CRTC is off: tick() announces it when it comes on
            if (!lost_reported_) send_event(KMSCAP_EVENT_MONITOR_LOST, "monitor is off (no mode set)");
            lost_reported_ = false;
            return;
        }
        if (lost_reported_) send_event(KMSCAP_EVENT_MONITOR_RESTORED, "monitor is back");
        else send_event(KMSCAP_EVENT_FORMAT_CHANGED, strfmt("%ux%u", width_, height_));
        lost_reported_ = false;
        send_buffers();
        return;
    }
    if (code == KMSCAP_ERR_PERMISSION || code == KMSCAP_ERR_TRANSPORT_UNAVAILABLE) {
        send_error(code, err);
        failed_ = true;
        waiting_ = false;
        return;
    }
    LOG_D("%s: not available yet: %s", target_monitor_.c_str(), err.c_str());
    retry_at_ = monotonic_ns() + kRetryNs;
}

void Stream::service(bool readable) {
    if (failed_) return;
    if (waiting_ || !reader_) {
        if (monotonic_ns() >= retry_at_) try_restore();
        return;
    }
    auto t = reader_->on_poll(readable);
    if (t) tick(*t);
}

void Stream::release(uint32_t generation, uint32_t buffer) {
    if (generation != generation_ || buffer >= bufs_.size()) return;  // old generation: already freed
    bufs_[buffer].busy = false;
}

void Stream::tick(const Tick& t) {
    missed_acc_ += t.missed;

    Scanout s;
    std::string err;
    ReadStatus st = reader_->sample(s, err);
    switch (st) {
        case ReadStatus::Ok:
            break;
        case ReadStatus::Off:
            if (!off_) {
                off_ = true;
                send_event(KMSCAP_EVENT_MONITOR_LOST, "monitor is off (no mode set)");
            }
            return;
        case ReadStatus::Reconfigure:
            lose(err.empty() ? "display configuration changed" : err, true);
            return;
        case ReadStatus::Transient:
            return;
        case ReadStatus::Fatal:
            send_error(KMSCAP_ERR_PERMISSION, err);
            failed_ = true;
            return;
    }

    // A monitor that comes back, or a new size, gets a new generation of buffers: buffers of an
    // old generation are never written again, whatever the client still holds.
    if (off_ || s.width != width_ || s.height != height_ || bufs_.empty()) {
        const bool was_off = off_;
        off_ = false;
        if (!alloc_buffers(s.width, s.height, err)) {
            lose("cannot allocate buffers: " + err, true);
            return;
        }
        refresh_mhz_ = s.refresh_mhz;
        Scanout probe = s;
        probe_source(probe);
        if (was_off) send_event(KMSCAP_EVENT_MONITOR_RESTORED, "monitor is on");
        else send_event(KMSCAP_EVENT_FORMAT_CHANGED, strfmt("%ux%u", width_, height_));
        send_buffers();
    }
    refresh_mhz_ = s.refresh_mhz;

    // A new picture: plane state (framebuffer, position, ...) or cursor differs from the
    // previous vblank.
    const bool want_cursor = !(p_.flags & KMSCAP_START_NO_CURSOR);
    bool fresh = !have_seen_ || s.layers.size() != seen_layers_.size() || (want_cursor && s.cursor_state != seen_cursor_);
    for (size_t i = 0; !fresh && i < s.layers.size(); ++i) fresh = !s.layers[i].same_state(seen_layers_[i]);
    have_seen_ = true;
    seen_layers_ = s.layers;
    for (auto& l : seen_layers_) l.fb.reset();
    seen_cursor_ = s.cursor_state;
    if (fresh) {
        // The previous picture was never delivered and is now gone: that is a dropped frame.
        // (Pictures skipped by the client's max_fps are not counted.)
        if (owed_new_ && owed_blocked_) ++dropped_acc_;
        owed_ = owed_new_ = true;
        owed_blocked_ = false;
        owed_seq_ = t.seq;
        owed_ns_ = t.ns;
    }

    const bool every = p_.flags & KMSCAP_START_EVERY_VBLANK;
    if (!owed_ && !every) return;

    // Frame-rate cap: hold the picture until the interval has passed (tolerate half a refresh
    // of jitter so 60 on a 60 Hz monitor does not halve).
    if (p_.max_fps && last_sent_ns_) {
        const int64_t interval = 1'000'000'000LL / p_.max_fps;
        const int64_t slack = refresh_mhz_ ? static_cast<int64_t>(5e11 / refresh_mhz_) : 0;
        if (t.ns - last_sent_ns_ < interval - slack) return;
    }

    // A free buffer. None: the client holds them all; the picture stays owed and goes out late
    // if nothing replaces it first.
    size_t idx = bufs_.size();
    for (size_t i = 0; i < bufs_.size(); ++i) {
        if (!bufs_[i].busy) {
            idx = i;
            break;
        }
    }
    if (idx == bufs_.size()) {
        owed_blocked_ = owed_new_;
        return;
    }

    st = reader_->resolve(s, want_cursor, err);
    if (st == ReadStatus::Fatal) {
        send_error(KMSCAP_ERR_PERMISSION, err);
        failed_ = true;
        return;
    }
    bool ok = st == ReadStatus::Ok;
    if (ok && !s.layers.empty() && s.layers[0].fb) {
        source_fourcc_ = s.layers[0].fb->fourcc;
        source_modifier_ = s.layers[0].fb->modifier;
    }

    Buffer& b = bufs_[idx];
    if (ok) {
        if (gpu_) {
            if (transport_ == KMSCAP_TRANSPORT_DMABUF) {
                ok = gpu_->draw(s, b.target, want_cursor, err);
            } else {
                ok = gpu_->draw(s, readback_, want_cursor, err) && gpu_->read_pixels(readback_, b.map, err);
            }
        } else {
            ok = cpu_compose(s, reader_->kms_fd(), b.map, width_, height_, width_ * 4, want_cursor, err);
        }
    }
    if (!ok) {
        owed_ = true;
        owed_blocked_ = owed_new_;
        const int64_t now = monotonic_ns();
        if (now - last_err_log_ > 1'000'000'000LL) {
            LOG_W("%s: frame not captured: %s", target_monitor_.c_str(), err.c_str());
            last_err_log_ = now;
        }
        if (++consecutive_errors_ >= kMaxConsecutiveErrors) {
            consecutive_errors_ = 0;
            lose("capture keeps failing (" + err + "); setting up again", true);
        }
        return;
    }
    consecutive_errors_ = 0;

    kmscap_frame f{};
    kmscap_init_header(&f.h, KMSCAP_MSG_FRAME, sizeof(f));
    f.generation = generation_;
    f.buffer = static_cast<uint32_t>(idx);
    f.frame_seq = frame_seq_++;
    // A picture that waited for a buffer is stamped with the vblank it appeared at.
    f.vblank_seq = owed_new_ ? owed_seq_ : t.seq;
    f.vblank_ns = owed_new_ ? owed_ns_ : t.ns;
    f.ready_ns = monotonic_ns();
    f.missed_vblanks = missed_acc_;
    f.dropped_frames = dropped_acc_;
    if (want_cursor && s.cursor.visible) {
        f.flags |= KMSCAP_FRAME_CURSOR_VISIBLE;
        f.cursor_x = s.cursor.x;
        f.cursor_y = s.cursor.y;
    }
    if (t.timer) f.flags |= KMSCAP_FRAME_TIMER_TIMING;
    if (!owed_) f.flags |= KMSCAP_FRAME_REPEAT;

    b.busy = true;
    if (!out_.send(&f, sizeof(f))) {
        b.busy = false;
        return;
    }
    missed_acc_ = 0;
    dropped_acc_ = 0;
    owed_ = owed_new_ = owed_blocked_ = false;
    last_sent_ns_ = t.ns;
}

}  // namespace kmscap
