// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/kmsgrab.cpp (wrapper_fb, card_t::init/fb/handleFD/plane_props,
// display_t::init, display_t::update_cursor, display_t::refresh, empty_plane_timer).
// Copyright (C) LizardByte and the Sunshine contributors. Licensed under GPL-3.0-only.
//
// Reads the scanout of one CRTC straight from KMS.
//
// Differences from Sunshine's kmsgrab:
//  - paced by vblank events on the CRTC (drmWaitVBlank), not a sleep timer, so each refresh
//    is looked at once and its kernel timestamp is the frame timestamp;
//  - every plane on the CRTC (primary, overlays, cursor) is read with its SRC/CRTC rectangle,
//    zpos, rotation, alpha and blend mode, not only one plane;
//  - property ids are looked up once; each frame costs one ioctl per plane.
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <map>

#include <drm_fourcc.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "caps.h"
#include "pixel.h"
#include "reader.h"

namespace kmscap {

namespace {

constexpr int64_t kEmptyPlaneReinitNs = 250'000'000;  // Sunshine: empty_plane_timer {250ms}
constexpr int64_t kHdrRecheckNs = 1'000'000'000;
constexpr int64_t kNoVblankNs = 1'000'000'000;

// Sunshine's wrapper_fb: framebuffer metadata plus the GEM handles drmModeGetFB2() opened
// in our file, closed (once each) on destruction.
struct FbHandles {
    int card_fd = -1;
    uint32_t fb_id = 0, width = 0, height = 0, fourcc = 0;
    uint64_t modifier = DRM_FORMAT_MOD_INVALID;
    std::array<uint32_t, 4> handles{}, pitches{}, offsets{};

    ~FbHandles() {
        for (size_t i = 0; i < handles.size(); ++i) {
            if (!handles[i]) continue;
            bool dup = false;
            for (size_t j = 0; j < i; ++j) dup |= handles[j] == handles[i];
            if (dup) continue;
            drm_gem_close close_args{};
            close_args.handle = handles[i];
            drmIoctl(card_fd, DRM_IOCTL_GEM_CLOSE, &close_args);
        }
    }
};

// drmModeGetFB2 (or the legacy drmModeGetFB) with CAP_SYS_ADMIN raised: without it, or DRM
// master, the kernel leaves the handles zero.
std::shared_ptr<FbHandles> get_fb(int card_fd, uint32_t fb_id) {
    drmModeFB2Ptr fb2 = nullptr;
    drmModeFBPtr fb = nullptr;
    {
        caps::ScopedSysAdmin admin;
        fb2 = drmModeGetFB2(card_fd, fb_id);
        if (!fb2) fb = drmModeGetFB(card_fd, fb_id);
    }
    auto out = std::make_shared<FbHandles>();
    out->card_fd = card_fd;
    out->fb_id = fb_id;
    if (fb2) {
        out->width = fb2->width;
        out->height = fb2->height;
        out->fourcc = fb2->pixel_format;
        out->modifier = (fb2->flags & DRM_MODE_FB_MODIFIERS) ? fb2->modifier : DRM_FORMAT_MOD_INVALID;
        std::copy_n(fb2->handles, 4, out->handles.begin());
        std::copy_n(fb2->pitches, 4, out->pitches.begin());
        std::copy_n(fb2->offsets, 4, out->offsets.begin());
        drmModeFreeFB2(fb2);
        return out;
    }
    if (fb) {
        out->width = fb->width;
        out->height = fb->height;
        out->fourcc = fb->depth == 30 ? DRM_FORMAT_XRGB2101010 : DRM_FORMAT_XRGB8888;
        out->handles[0] = fb->handle;
        out->pitches[0] = fb->pitch;
        drmModeFreeFB(fb);
        return out;
    }
    return nullptr;
}

struct PlaneInfo {
    uint32_t id = 0;
    uint64_t type = DRM_PLANE_TYPE_OVERLAY;
    std::map<std::string, uint32_t> prop;  // name -> property id
    std::map<std::string, std::map<uint64_t, std::string>> enums;  // enum property values

    uint32_t id_of(const char* name) const {
        auto it = prop.find(name);
        return it == prop.end() ? 0 : it->second;
    }
    std::string enum_name(const char* name, uint64_t value) const {
        auto it = enums.find(name);
        if (it == enums.end()) return {};
        auto v = it->second.find(value);
        return v == it->second.end() ? std::string() : v->second;
    }
};

// Values of a plane's properties for one frame.
struct PlaneValues {
    std::map<uint32_t, uint64_t> v;
    bool has(uint32_t id) const { return id && v.count(id); }
    uint64_t get(uint32_t id, uint64_t def = 0) const {
        auto it = v.find(id);
        return (id && it != v.end()) ? it->second : def;
    }
};

uint32_t vblank_crtc_bits(int crtc_index) {
    if (crtc_index <= 0) return 0;
    if (crtc_index == 1) return DRM_VBLANK_SECONDARY;
    return (static_cast<uint32_t>(crtc_index) << DRM_VBLANK_HIGH_CRTC_SHIFT) & DRM_VBLANK_HIGH_CRTC_MASK;
}

class KmsReader final : public Reader {
public:
    bool init(const MonitorDesc& m, std::string& err, bool* permission);

    std::string monitor_name() const override { return mon_.card + ":" + mon_.name; }
    std::string short_name() const override { return mon_.name; }
    int gpu_fd() const override { return render_fd_.valid() ? render_fd_.get() : -1; }
    int kms_fd() const override { return card_.get(); }
    bool hdr() const override { return hdr_; }

    int poll_fd() const override { return vblank_ok_ ? card_.get() : -1; }
    int timeout_ms() const override;
    std::optional<Tick> on_poll(bool readable) override;

    ReadStatus sample(Scanout& s, std::string& err) override;
    ReadStatus resolve(Scanout& s, bool want_cursor, std::string& err) override;

private:
    bool request_vblank_event(uint32_t seq32, bool absolute);
    uint64_t extend_seq(uint32_t seq32);
    void update_cursor(std::string& err);
    bool read_hdr();
    PlaneValues values(const PlaneInfo& p) const;

    static void on_vblank(int, unsigned int seq, unsigned int sec, unsigned int usec, void* data) {
        auto* self = static_cast<KmsReader*>(data);
        self->event_seq_ = seq;
        self->event_ns_ = static_cast<int64_t>(sec) * 1000000000LL + static_cast<int64_t>(usec) * 1000LL;
        self->got_event_ = true;
    }

    MonitorDesc mon_;
    Fd card_;
    Fd render_fd_;
    uint32_t crtc_id_ = 0;
    int crtc_index_ = -1;
    bool atomic_ = false;
    std::vector<PlaneInfo> planes_;
    uint32_t hdr_prop_ = 0;
    uint64_t hdr_blob_ = 0;
    bool hdr_ = false;
    int64_t hdr_checked_ns_ = 0;

    // vblank pacing
    bool vblank_ok_ = false;
    bool event_pending_ = false;
    bool got_event_ = false;
    uint32_t event_seq_ = 0;
    int64_t event_ns_ = 0;
    uint32_t last_seq32_ = 0;
    uint64_t seq_high_ = 0;
    bool have_last_ = false;
    uint64_t last_tick_seq_ = 0;
    int64_t last_event_wall_ = 0;
    // timer fallback
    int64_t period_ns_ = 16'666'667;
    int64_t next_deadline_ = 0;
    uint64_t timer_count_ = 0;
    bool warned_timer_ = false;

    int64_t empty_since_ = 0;

    // cursor plane state from the last sample()
    uint32_t cur_plane_ = 0;
    uint32_t cur_fb_ = 0;
    uint64_t cur_src_[4] = {};
    int32_t cur_x_ = 0, cur_y_ = 0;
    uint32_t cur_w_ = 0, cur_h_ = 0;
    // last cursor image read (Sunshine's captured_cursor)
    CursorImage cursor_;
    uint32_t cursor_img_fb_ = 0;
    uint64_t cursor_img_src_[4] = {};
    bool cursor_broken_ = false;
};

bool KmsReader::init(const MonitorDesc& m, std::string& err, bool* permission) {
    mon_ = m;
    crtc_id_ = m.crtc_id;
    crtc_index_ = m.crtc_index;
    *permission = false;

    {
        // As in Sunshine, open the card with CAP_SYS_ADMIN raised: the kernel then marks the
        // file authenticated, so the GPU can also be used through it if there is no render node.
        caps::ScopedSysAdmin admin;
        card_.reset(open(m.card_path.c_str(), O_RDWR | O_CLOEXEC));
    }
    if (!card_.valid()) {
        err = strfmt("cannot open %s: %s", m.card_path.c_str(), std::strerror(errno));
        *permission = errno == EACCES || errno == EPERM;
        return false;
    }
    release_master(card_.get());
    if (drmSetClientCap(card_.get(), DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) != 0) {
        err = m.card_path + ": driver does not support universal planes";
        return false;
    }
    atomic_ = drmSetClientCap(card_.get(), DRM_CLIENT_CAP_ATOMIC, 1) == 0;
    if (!atomic_) LOG_W("%s: no atomic modesetting; plane positions and the cursor may be wrong", m.card_path.c_str());

    if (char* rn = drmGetRenderDeviceNameFromFd(card_.get())) {
        render_fd_.reset(open(rn, O_RDWR | O_CLOEXEC));
        if (!render_fd_.valid()) LOG_W("cannot open render node %s: %s", rn, std::strerror(errno));
        free(rn);
    }

    // Planes that can be on this CRTC, with their property ids.
    drmModePlaneResPtr pres = drmModeGetPlaneResources(card_.get());
    if (!pres) {
        err = "drmModeGetPlaneResources failed: " + std::string(std::strerror(errno));
        return false;
    }
    for (uint32_t i = 0; i < pres->count_planes; ++i) {
        drmModePlanePtr p = drmModeGetPlane(card_.get(), pres->planes[i]);
        if (!p) continue;
        const bool ours = crtc_index_ >= 0 && (p->possible_crtcs & (1u << crtc_index_));
        const uint32_t pid = p->plane_id;
        drmModeFreePlane(p);
        if (!ours) continue;

        PlaneInfo info;
        info.id = pid;
        if (drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(card_.get(), pid, DRM_MODE_OBJECT_PLANE)) {
            for (uint32_t k = 0; k < props->count_props; ++k) {
                drmModePropertyPtr pr = drmModeGetProperty(card_.get(), props->props[k]);
                if (!pr) continue;
                info.prop[pr->name] = pr->prop_id;
                if (std::strcmp(pr->name, "type") == 0) info.type = props->prop_values[k];
                if (pr->flags & DRM_MODE_PROP_ENUM) {
                    for (int e = 0; e < pr->count_enums; ++e) info.enums[pr->name][pr->enums[e].value] = pr->enums[e].name;
                }
                drmModeFreeProperty(pr);
            }
            drmModeFreeObjectProperties(props);
        }
        planes_.push_back(std::move(info));
    }
    drmModeFreePlaneResources(pres);
    if (planes_.empty()) {
        err = "no planes for CRTC " + std::to_string(crtc_id_);
        return false;
    }

    if (drmModeObjectPropertiesPtr props =
            drmModeObjectGetProperties(card_.get(), m.connector_id, DRM_MODE_OBJECT_CONNECTOR)) {
        for (uint32_t k = 0; k < props->count_props; ++k) {
            drmModePropertyPtr pr = drmModeGetProperty(card_.get(), props->props[k]);
            if (!pr) continue;
            if (std::strcmp(pr->name, "HDR_OUTPUT_METADATA") == 0) hdr_prop_ = pr->prop_id;
            drmModeFreeProperty(pr);
        }
        drmModeFreeObjectProperties(props);
    }
    read_hdr();

    if (m.refresh_mhz) period_ns_ = static_cast<int64_t>(1e12 / m.refresh_mhz);

    // Check now that we may read framebuffers, so a missing capability is a clear error at
    // START rather than a stream with no frames.
    Scanout probe;
    std::string serr;
    if (sample(probe, serr) == ReadStatus::Ok && !probe.layers.empty()) {
        auto fb = get_fb(card_.get(), probe.layers[0].fb_id);
        if (fb && !fb->handles[0]) {
            *permission = true;
            err = "the kernel returns no framebuffer handles: kmscap needs CAP_SYS_ADMIN "
                  "(sudo setcap cap_sys_admin+p <path to kmscap>), see README";
            return false;
        }
    }
    empty_since_ = 0;

    last_event_wall_ = monotonic_ns();
    vblank_ok_ = request_vblank_event(1, false);
    if (!vblank_ok_) LOG_W("%s: vblank events unavailable (%s); pacing with a timer", monitor_name().c_str(),
                           std::strerror(errno));
    next_deadline_ = monotonic_ns() + period_ns_;
    LOG_I("%s: capturing CRTC %u (index %d), %zu planes, %s, render node %s", monitor_name().c_str(), crtc_id_,
          crtc_index_, planes_.size(), atomic_ ? "atomic" : "legacy", render_fd_.valid() ? "yes" : "no");
    return true;
}

bool KmsReader::read_hdr() {
    if (!hdr_prop_) return false;
    uint64_t blob = 0;
    if (drmModeObjectPropertiesPtr props =
            drmModeObjectGetProperties(card_.get(), mon_.connector_id, DRM_MODE_OBJECT_CONNECTOR)) {
        for (uint32_t k = 0; k < props->count_props; ++k)
            if (props->props[k] == hdr_prop_) blob = props->prop_values[k];
        drmModeFreeObjectProperties(props);
    }
    const bool changed = blob != hdr_blob_;
    hdr_blob_ = blob;
    hdr_ = false;
    if (blob) {
        if (drmModePropertyBlobPtr b = drmModeGetPropertyBlob(card_.get(), static_cast<uint32_t>(blob))) {
            if (b->length >= 5) {
                const auto* d = static_cast<const uint8_t*>(b->data);
                uint32_t type;
                std::memcpy(&type, d, 4);
                hdr_ = type == 0 && d[4] != 0;  // eotf: 2 = PQ, 3 = HLG
            }
            drmModeFreePropertyBlob(b);
        }
    }
    hdr_checked_ns_ = monotonic_ns();
    return changed;
}

bool KmsReader::request_vblank_event(uint32_t seq32, bool absolute) {
    drmVBlank vbl{};
    vbl.request.type = static_cast<drmVBlankSeqType>((absolute ? DRM_VBLANK_ABSOLUTE : DRM_VBLANK_RELATIVE) |
                                                     DRM_VBLANK_EVENT | vblank_crtc_bits(crtc_index_));
    vbl.request.sequence = seq32;
    vbl.request.signal = reinterpret_cast<unsigned long>(this);
    if (drmWaitVBlank(card_.get(), &vbl) != 0) {
        event_pending_ = false;
        return false;
    }
    event_pending_ = true;
    return true;
}

uint64_t KmsReader::extend_seq(uint32_t s) {
    if (have_last_ && s < last_seq32_ && (last_seq32_ - s) > 0x80000000u) seq_high_ += 1ull << 32;
    last_seq32_ = s;
    return seq_high_ | s;
}

int KmsReader::timeout_ms() const {
    // With vblank events: if none arrives for a second the CRTC probably went off; look again.
    const int64_t deadline = vblank_ok_ ? last_event_wall_ + kNoVblankNs : next_deadline_;
    const int64_t left = deadline - monotonic_ns();
    return left <= 0 ? 0 : static_cast<int>((left + 999'999) / 1'000'000);
}

std::optional<Tick> KmsReader::on_poll(bool readable) {
    const int64_t now = monotonic_ns();
    if (vblank_ok_) {
        got_event_ = false;
        if (readable) {
            drmEventContext ctx{};
            ctx.version = 2;
            ctx.vblank_handler = &KmsReader::on_vblank;
            drmHandleEvent(card_.get(), &ctx);
        }
        if (!got_event_) {
            // Woken for something else (a client message, another DRM event).
            if (now - last_event_wall_ < kNoVblankNs) return std::nullopt;
            // No vblank for a second. Report a tick so the stream looks at the CRTC (it is
            // probably off), and arm the event again.
            last_event_wall_ = now;
            vblank_ok_ = request_vblank_event(1, false);
            if (!vblank_ok_) next_deadline_ = now + period_ns_;
            return Tick{timer_count_++, now, 0, true};
        }
        event_pending_ = false;
        last_event_wall_ = now;

        // The event may have waited in the queue; ask for the current count and its time.
        uint32_t cur = event_seq_;
        int64_t cur_ns = event_ns_;
        drmVBlank q{};
        q.request.type = static_cast<drmVBlankSeqType>(DRM_VBLANK_RELATIVE | vblank_crtc_bits(crtc_index_));
        q.request.sequence = 0;
        if (drmWaitVBlank(card_.get(), &q) == 0) {
            cur = q.reply.sequence;
            cur_ns = static_cast<int64_t>(q.reply.tval_sec) * 1000000000LL + static_cast<int64_t>(q.reply.tval_usec) * 1000LL;
        }
        const uint64_t seq = extend_seq(cur);
        Tick t{seq, cur_ns, 0, false};
        if (have_last_ && seq > last_tick_seq_ + 1) t.missed = static_cast<uint32_t>(seq - last_tick_seq_ - 1);
        have_last_ = true;
        last_tick_seq_ = seq;

        if (!request_vblank_event(cur + 1, true) && !request_vblank_event(1, false)) {
            vblank_ok_ = false;
            next_deadline_ = now + period_ns_;
            LOG_W("%s: vblank events stopped (%s); pacing with a timer", monitor_name().c_str(), std::strerror(errno));
        }
        return t;
    }

    // Timer pacing (no vblank events).
    if (now < next_deadline_) return std::nullopt;
    if (!warned_timer_) {
        LOG_I("%s: timer pacing at %.3f Hz", monitor_name().c_str(), 1e9 / static_cast<double>(period_ns_));
        warned_timer_ = true;
    }
    next_deadline_ += period_ns_;
    if (next_deadline_ < now) next_deadline_ = now + period_ns_;
    // Every few seconds, see whether vblank events work again (CRTC back on).
    if (++timer_count_ % 64 == 0 && request_vblank_event(1, false)) {
        vblank_ok_ = true;
        LOG_I("%s: vblank events available again", monitor_name().c_str());
    }
    return Tick{timer_count_, now, 0, true};
}

PlaneValues KmsReader::values(const PlaneInfo& p) const {
    PlaneValues out;
    if (drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(card_.get(), p.id, DRM_MODE_OBJECT_PLANE)) {
        for (uint32_t k = 0; k < props->count_props; ++k) out.v[props->props[k]] = props->prop_values[k];
        drmModeFreeObjectProperties(props);
    }
    return out;
}

ReadStatus KmsReader::sample(Scanout& s, std::string& err) {
    drmModeCrtcPtr crtc = drmModeGetCrtc(card_.get(), crtc_id_);
    if (!crtc) {
        err = strfmt("CRTC %u is gone", crtc_id_);
        return ReadStatus::Reconfigure;
    }
    if (!crtc->mode_valid) {
        drmModeFreeCrtc(crtc);
        return ReadStatus::Off;
    }
    s.width = crtc->mode.hdisplay;
    s.height = crtc->mode.vdisplay;
    s.refresh_mhz = mode_refresh_mhz(crtc->mode.clock, crtc->mode.htotal, crtc->mode.vtotal, crtc->mode.flags);
    if (s.refresh_mhz) period_ns_ = static_cast<int64_t>(1e12 / s.refresh_mhz);
    const int32_t crtc_x = static_cast<int32_t>(crtc->x), crtc_y = static_cast<int32_t>(crtc->y);
    drmModeFreeCrtc(crtc);

    s.layers.clear();
    cur_plane_ = 0;
    cur_fb_ = 0;

    for (const auto& p : planes_) {
        uint32_t plane_crtc = 0, fb_id = 0;
        PlaneValues pv;
        const bool use_props = atomic_ && p.id_of("CRTC_ID") && p.id_of("FB_ID");
        if (use_props) {
            pv = values(p);
            plane_crtc = static_cast<uint32_t>(pv.get(p.id_of("CRTC_ID")));
            fb_id = static_cast<uint32_t>(pv.get(p.id_of("FB_ID")));
        } else if (drmModePlanePtr dp = drmModeGetPlane(card_.get(), p.id)) {
            plane_crtc = dp->crtc_id;
            fb_id = dp->fb_id;
            drmModeFreePlane(dp);
        }
        if (plane_crtc != crtc_id_ || fb_id == 0) continue;

        const bool have_rects = use_props && pv.has(p.id_of("SRC_W")) && pv.has(p.id_of("CRTC_W"));

        if (p.type == DRM_PLANE_TYPE_CURSOR) {
            if (!have_rects) continue;  // Sunshine: cursor needs atomic plane properties
            cur_plane_ = p.id;
            cur_fb_ = fb_id;
            cur_src_[0] = pv.get(p.id_of("SRC_X"));
            cur_src_[1] = pv.get(p.id_of("SRC_Y"));
            cur_src_[2] = pv.get(p.id_of("SRC_W"));
            cur_src_[3] = pv.get(p.id_of("SRC_H"));
            cur_x_ = static_cast<int32_t>(static_cast<int64_t>(pv.get(p.id_of("CRTC_X"))));
            cur_y_ = static_cast<int32_t>(static_cast<int64_t>(pv.get(p.id_of("CRTC_Y"))));
            cur_w_ = static_cast<uint32_t>(pv.get(p.id_of("CRTC_W")));
            cur_h_ = static_cast<uint32_t>(pv.get(p.id_of("CRTC_H")));
            continue;
        }

        Layer l;
        l.plane_id = p.id;
        l.fb_id = fb_id;
        if (have_rects) {
            l.src_x = static_cast<double>(pv.get(p.id_of("SRC_X"))) / 65536.0;
            l.src_y = static_cast<double>(pv.get(p.id_of("SRC_Y"))) / 65536.0;
            l.src_w = static_cast<double>(pv.get(p.id_of("SRC_W"))) / 65536.0;
            l.src_h = static_cast<double>(pv.get(p.id_of("SRC_H"))) / 65536.0;
            l.dst_x = static_cast<int32_t>(static_cast<int64_t>(pv.get(p.id_of("CRTC_X"))));
            l.dst_y = static_cast<int32_t>(static_cast<int64_t>(pv.get(p.id_of("CRTC_Y"))));
            l.dst_w = static_cast<uint32_t>(pv.get(p.id_of("CRTC_W")));
            l.dst_h = static_cast<uint32_t>(pv.get(p.id_of("CRTC_H")));
        } else {
            // Legacy: the primary plane shows the framebuffer from the CRTC's x/y (as in
            // Sunshine, which crops at crtc->x/y), unscaled.
            l.src_x = crtc_x;
            l.src_y = crtc_y;
            l.src_w = s.width;
            l.src_h = s.height;
            l.dst_w = s.width;
            l.dst_h = s.height;
        }
        l.zpos = pv.has(p.id_of("zpos")) ? pv.get(p.id_of("zpos")) : (p.type == DRM_PLANE_TYPE_PRIMARY ? 0 : 1);
        l.rotation = pv.has(p.id_of("rotation")) ? static_cast<uint32_t>(pv.get(p.id_of("rotation"))) : 1u;
        if (pv.has(p.id_of("alpha"))) l.alpha = static_cast<float>(pv.get(p.id_of("alpha"))) / 65535.0f;
        const std::string blend = pv.has(p.id_of("pixel blend mode"))
                                      ? p.enum_name("pixel blend mode", pv.get(p.id_of("pixel blend mode")))
                                      : std::string("Pre-multiplied");
        l.blend = blend == "None" ? Blend::Opaque : blend == "Coverage" ? Blend::Coverage : Blend::Premultiplied;
        s.layers.push_back(l);
    }

    std::stable_sort(s.layers.begin(), s.layers.end(), [](const Layer& a, const Layer& b) {
        return a.zpos != b.zpos ? a.zpos < b.zpos : a.plane_id < b.plane_id;
    });
    // Nothing is below the bottom plane but black; treat it as opaque.
    if (!s.layers.empty()) s.layers.front().blend = Blend::Opaque;

    // Sunshine: a plane that stays without a framebuffer will not get the picture back by
    // itself (the compositor moved to another plane, or restarted): set up again.
    const int64_t now = monotonic_ns();
    if (s.layers.empty()) {
        if (!empty_since_) empty_since_ = now;
        if (now - empty_since_ > kEmptyPlaneReinitNs) {
            empty_since_ = 0;
            err = "no plane on the CRTC has had a framebuffer for 250 ms";
            return ReadStatus::Reconfigure;
        }
    } else {
        empty_since_ = 0;
    }

    if (now - hdr_checked_ns_ > kHdrRecheckNs && read_hdr()) {
        err = hdr_ ? "monitor switched to HDR" : "monitor switched HDR off";
        return ReadStatus::Reconfigure;
    }

    // Cursor fingerprint: anything that changes what the cursor looks like or where it is.
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    if (cur_fb_) {
        mix(cur_fb_);
        for (uint64_t v : cur_src_) mix(v);
        mix(static_cast<uint32_t>(cur_x_));
        mix(static_cast<uint32_t>(cur_y_));
        mix(cur_w_);
        mix(cur_h_);
    } else {
        h = 0;
    }
    s.cursor_state = h;
    return ReadStatus::Ok;
}

ReadStatus KmsReader::resolve(Scanout& s, bool want_cursor, std::string& err) {
    for (auto& l : s.layers) {
        auto fb = get_fb(card_.get(), l.fb_id);
        if (!fb) {
            // Happens when the compositor destroys the framebuffer between sample and here.
            err = strfmt("framebuffer %u went away: %s", l.fb_id, std::strerror(errno));
            return ReadStatus::Transient;
        }
        if (!fb->handles[0]) {
            err = "no framebuffer handle (CAP_SYS_ADMIN missing?)";
            return ReadStatus::Fatal;
        }
        auto d = std::make_shared<FbDesc>();
        d->width = fb->width;
        d->height = fb->height;
        d->fourcc = fb->fourcc;
        d->modifier = fb->modifier;
        d->fb_id = fb->fb_id;
        d->gem_handle0 = fb->handles[0];
        for (int i = 0; i < 4 && fb->handles[i]; ++i) {
            int pfd = -1;
            if (drmPrimeHandleToFD(card_.get(), fb->handles[i], DRM_CLOEXEC, &pfd) != 0) {
                err = strfmt("cannot export framebuffer %u plane %d: %s", fb->fb_id, i, std::strerror(errno));
                return ReadStatus::Transient;
            }
            d->fds[i].reset(pfd);
            d->offsets[i] = fb->offsets[i];
            d->pitches[i] = fb->pitches[i];
            d->planes = i + 1;
        }
        struct stat st{};
        if (fstat(d->fds[0].get(), &st) == 0) d->inode = st.st_ino;

        // YUV hints for overlay planes showing video.
        for (const auto& p : planes_) {
            if (p.id != l.plane_id) continue;
            PlaneValues pv = values(p);
            const std::string enc = p.enum_name("COLOR_ENCODING", pv.get(p.id_of("COLOR_ENCODING")));
            const std::string range = p.enum_name("COLOR_RANGE", pv.get(p.id_of("COLOR_RANGE")));
            d->color_encoding = enc.find("709") != std::string::npos ? 1 : enc.find("2020") != std::string::npos ? 2 : 0;
            d->color_range = range.find("full") != std::string::npos ? 1 : 0;
        }
        l.fb = std::move(d);
        s.keepalive.push_back(fb);
    }

    if (want_cursor) {
        update_cursor(err);
        s.cursor = cursor_;
        s.cursor.visible = cursor_.visible && cur_fb_ != 0;
        s.cursor.x = cur_x_;
        s.cursor.y = cur_y_;
        s.cursor.dst_w = cur_w_;
        s.cursor.dst_h = cur_h_;
    } else {
        s.cursor.visible = false;
    }
    return ReadStatus::Ok;
}

// Sunshine's display_t::update_cursor(): read the cursor plane's image only when its
// framebuffer or source rectangle changed.
void KmsReader::update_cursor(std::string& err) {
    if (cursor_broken_) return;
    if (!cur_fb_) {
        cursor_.visible = false;
        cursor_img_fb_ = 0;
        return;
    }
    if (cur_fb_ == cursor_img_fb_ && std::equal(cur_src_, cur_src_ + 4, cursor_img_src_)) return;

    auto fb = get_fb(card_.get(), cur_fb_);
    if (!fb || !fb->handles[0]) {
        cursor_.visible = false;  // not currently visible
        return;
    }
    // All known cursor planes in the wild are 32 bpp and linear.
    if (!is_cursor_32bpp_format(fb->fourcc)) {
        LOG_E("unsupported cursor format %s; cursor will not be captured", fourcc_name(fb->fourcc).c_str());
        cursor_.visible = false;
        cursor_broken_ = true;
        return;
    }
    if (fb->modifier != DRM_FORMAT_MOD_LINEAR && fb->modifier != DRM_FORMAT_MOD_INVALID) {
        LOG_E("unsupported non-linear cursor modifier %s; cursor will not be captured", modifier_name(fb->modifier).c_str());
        cursor_.visible = false;
        cursor_broken_ = true;
        return;
    }

    // SRC_* are 16.16 fixed point.
    const uint64_t src_x = cur_src_[0] >> 16, src_y = cur_src_[1] >> 16;
    const uint64_t src_w = cur_src_[2] >> 16, src_h = cur_src_[3] >> 16;
    if (src_w == 0 || src_h == 0 || src_x + src_w > fb->width || src_y + src_h > fb->height) {
        err = strfmt("illegal cursor source %llux%llu+%llu+%llu in %ux%u", static_cast<unsigned long long>(src_w),
                     static_cast<unsigned long long>(src_h), static_cast<unsigned long long>(src_x),
                     static_cast<unsigned long long>(src_y), fb->width, fb->height);
        cursor_.visible = false;
        return;
    }

    int pfd = -1;
    if (drmPrimeHandleToFD(card_.get(), fb->handles[0], DRM_CLOEXEC, &pfd) != 0) {
        cursor_.visible = false;
        return;
    }
    Fd plane_fd(pfd);

    const size_t map_size = static_cast<size_t>(fb->offsets[0]) + static_cast<size_t>(fb->pitches[0]) * fb->height;
    void* map = mmap(nullptr, map_size, PROT_READ, MAP_SHARED, plane_fd.get(), 0);
    bool dumb = false;
    // ENOSYS: map it as a dumb buffer instead (needed on NVIDIA).
    if (map == MAP_FAILED && (errno == ENOSYS || errno == ENODEV || errno == EINVAL)) {
        drm_mode_map_dumb md{};
        md.handle = fb->handles[0];
        if (drmIoctl(card_.get(), DRM_IOCTL_MODE_MAP_DUMB, &md) == 0) {
            map = mmap(nullptr, map_size, PROT_READ, MAP_SHARED, card_.get(), static_cast<off_t>(md.offset));
            dumb = true;
        }
    }
    if (map == MAP_FAILED) {
        LOG_E("cannot map the cursor framebuffer: %s; cursor will not be captured", std::strerror(errno));
        cursor_.visible = false;
        cursor_broken_ = true;
        return;
    }

    dma_buf_sync sync{};
    if (!dumb) {
        sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
        drmIoctl(plane_fd.get(), DMA_BUF_IOCTL_SYNC, &sync);
    }
    cursor_.rgba.resize(static_cast<size_t>(src_w * src_h * 4));
    const auto* base = static_cast<const uint8_t*>(map) + fb->offsets[0];
    for (uint64_t y = 0; y < src_h; ++y) {
        std::memcpy(cursor_.rgba.data() + y * src_w * 4, base + (y + src_y) * fb->pitches[0] + src_x * 4, src_w * 4);
    }
    if (!dumb) {
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
        drmIoctl(plane_fd.get(), DMA_BUF_IOCTL_SYNC, &sync);
    }
    munmap(map, map_size);

    cursor_pixels_to_rgba(cursor_.rgba.data(), static_cast<size_t>(src_w * src_h), fb->fourcc);
    cursor_.visible = true;
    cursor_.src_w = static_cast<uint32_t>(src_w);
    cursor_.src_h = static_cast<uint32_t>(src_h);
    ++cursor_.serial;
    cursor_img_fb_ = cur_fb_;
    std::copy(cur_src_, cur_src_ + 4, cursor_img_src_);
}

}  // namespace

std::unique_ptr<Reader> make_kms_reader(const MonitorDesc& m, std::string& err, bool* permission) {
    auto r = std::make_unique<KmsReader>();
    if (!r->init(m, err, permission)) return nullptr;
    return r;
}

}  // namespace kmscap
