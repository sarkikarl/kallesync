// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/kmsgrab.cpp (from_view, card_t::monitors, enumerate_kms_displays).
// Copyright (C) LizardByte and the Sunshine contributors. Licensed under GPL-3.0-only.
#include "monitors.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include <fcntl.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "util.h"

namespace kmscap {

namespace fs = std::filesystem;

uint32_t connector_type_from_name(const std::string& s) {
    // This list is Sunshine's from_view(), which was built from libdrm
    // (drmModeGetConnectorTypeName), weston and mutter connector names.
    struct Alias {
        const char* name;
        uint32_t type;
    };
    static const Alias aliases[] = {
        {"VGA", DRM_MODE_CONNECTOR_VGA},
        {"DVII", DRM_MODE_CONNECTOR_DVII},
        {"DVI-I", DRM_MODE_CONNECTOR_DVII},
        {"DVID", DRM_MODE_CONNECTOR_DVID},
        {"DVI-D", DRM_MODE_CONNECTOR_DVID},
        {"DVIA", DRM_MODE_CONNECTOR_DVIA},
        {"DVI-A", DRM_MODE_CONNECTOR_DVIA},
        {"Composite", DRM_MODE_CONNECTOR_Composite},
        {"SVIDEO", DRM_MODE_CONNECTOR_SVIDEO},
        {"S-Video", DRM_MODE_CONNECTOR_SVIDEO},
        {"LVDS", DRM_MODE_CONNECTOR_LVDS},
        {"Component", DRM_MODE_CONNECTOR_Component},
        {"9PinDIN", DRM_MODE_CONNECTOR_9PinDIN},
        {"DIN", DRM_MODE_CONNECTOR_9PinDIN},
        {"DisplayPort", DRM_MODE_CONNECTOR_DisplayPort},
        {"DP", DRM_MODE_CONNECTOR_DisplayPort},
        {"HDMIA", DRM_MODE_CONNECTOR_HDMIA},
        {"HDMI-A", DRM_MODE_CONNECTOR_HDMIA},
        {"HDMI", DRM_MODE_CONNECTOR_HDMIA},
        {"HDMIB", DRM_MODE_CONNECTOR_HDMIB},
        {"HDMI-B", DRM_MODE_CONNECTOR_HDMIB},
        {"TV", DRM_MODE_CONNECTOR_TV},
        {"eDP", DRM_MODE_CONNECTOR_eDP},
        {"Meta", DRM_MODE_CONNECTOR_VIRTUAL},  // GNOME Shell (Mutter) virtual monitor
        {"VIRTUAL", DRM_MODE_CONNECTOR_VIRTUAL},
        {"Virtual", DRM_MODE_CONNECTOR_VIRTUAL},
        {"DSI", DRM_MODE_CONNECTOR_DSI},
        {"DPI", DRM_MODE_CONNECTOR_DPI},
        {"WRITEBACK", DRM_MODE_CONNECTOR_WRITEBACK},
        {"Writeback", DRM_MODE_CONNECTOR_WRITEBACK},
        {"SPI", DRM_MODE_CONNECTOR_SPI},
#ifdef DRM_MODE_CONNECTOR_USB
        {"USB", DRM_MODE_CONNECTOR_USB},
#endif
    };
    for (const auto& a : aliases)
        if (s == a.name) return a.type;

    // "Unknown<N>" carries the raw type value.
    unsigned type = 0;
    if (s.rfind("Unknown", 0) == 0 && std::sscanf(s.c_str(), "Unknown%u", &type) == 1) return type;
    return DRM_MODE_CONNECTOR_Unknown;
}

std::string edid_description(const uint8_t* e, size_t len) {
    if (!e || len < 128) return {};
    static const uint8_t header[8] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
    if (std::memcmp(e, header, 8) != 0) return {};

    // Display descriptors at 54, 72, 90, 108; tag 0xFC = monitor name.
    for (size_t off = 54; off <= 108; off += 18) {
        const uint8_t* d = e + off;
        if (d[0] == 0 && d[1] == 0 && d[2] == 0 && d[3] == 0xfc) {
            std::string name;
            for (size_t i = 5; i < 18 && d[i] != 0x0a && d[i] != 0; ++i) {
                if (d[i] >= 0x20 && d[i] < 0x7f) name.push_back(static_cast<char>(d[i]));
            }
            while (!name.empty() && name.back() == ' ') name.pop_back();
            if (!name.empty()) return name;
        }
    }
    // Fall back to the PNP id and product code.
    const uint16_t mfg = static_cast<uint16_t>((e[8] << 8) | e[9]);
    char id[4] = {static_cast<char>('A' - 1 + ((mfg >> 10) & 0x1f)), static_cast<char>('A' - 1 + ((mfg >> 5) & 0x1f)),
                  static_cast<char>('A' - 1 + (mfg & 0x1f)), 0};
    const unsigned product = static_cast<unsigned>(e[10] | (e[11] << 8));
    return strfmt("%s %04x", id, product);
}

uint32_t mode_refresh_mhz(uint32_t clock_khz, uint16_t htotal, uint16_t vtotal, uint32_t flags) {
    if (htotal == 0 || vtotal == 0) return 0;
    uint64_t num = static_cast<uint64_t>(clock_khz) * 1000000ull;  // kHz -> mHz * pixels
    uint64_t den = static_cast<uint64_t>(htotal) * vtotal;
    if (flags & DRM_MODE_FLAG_INTERLACE) num *= 2;
    if (flags & DRM_MODE_FLAG_DBLSCAN) den *= 2;
    return static_cast<uint32_t>((num + den / 2) / den);
}

void release_master(int fd) {
    // The first process to open a card nobody else holds becomes its DRM master. A capture
    // tool must not keep that: a compositor starting later on this card could not take it.
    if (drmIsMaster(fd)) {
        drmDropMaster(fd);
        LOG_D("dropped DRM master on fd %d", fd);
    }
}

namespace {

struct DrmProps {
    drmModeObjectPropertiesPtr p = nullptr;
    int fd;
    DrmProps(int fd_, uint32_t id, uint32_t type) : fd(fd_) { p = drmModeObjectGetProperties(fd, id, type); }
    ~DrmProps() {
        if (p) drmModeFreeObjectProperties(p);
    }
    std::optional<uint64_t> get(const char* name) const {
        if (!p) return std::nullopt;
        for (uint32_t i = 0; i < p->count_props; ++i) {
            drmModePropertyPtr prop = drmModeGetProperty(fd, p->props[i]);
            if (!prop) continue;
            const bool match = std::strcmp(prop->name, name) == 0;
            drmModeFreeProperty(prop);
            if (match) return p->prop_values[i];
        }
        return std::nullopt;
    }
};

bool blob_hdr(int fd, uint64_t blob_id) {
    if (blob_id == 0) return false;
    drmModePropertyBlobPtr blob = drmModeGetPropertyBlob(fd, static_cast<uint32_t>(blob_id));
    if (!blob) return false;
    bool hdr = false;
    // struct hdr_output_metadata { __u32 metadata_type; struct hdr_metadata_infoframe {
    //   __u8 eotf; ... } } -- eotf 0 is SDR gamma; 2 (PQ) and 3 (HLG) are HDR.
    if (blob->length >= 5) {
        const auto* b = static_cast<const uint8_t*>(blob->data);
        uint32_t type;
        std::memcpy(&type, b, 4);
        hdr = type == 0 && b[4] != 0;
    }
    drmModeFreePropertyBlob(blob);
    return hdr;
}

void enumerate_card(const fs::path& path, std::vector<MonitorDesc>& out) {
    Fd fd(open(path.c_str(), O_RDWR | O_CLOEXEC));
    if (!fd.valid()) fd.reset(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (!fd.valid()) {
        LOG_D("%s: cannot open: %s", path.c_str(), std::strerror(errno));
        return;
    }
    release_master(fd.get());
    drmSetClientCap(fd.get(), DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetClientCap(fd.get(), DRM_CLIENT_CAP_ATOMIC, 1);

    std::string driver = "unknown";
    if (drmVersionPtr v = drmGetVersion(fd.get())) {
        if (v->name) driver = v->name;
        drmFreeVersion(v);
    }
    bool render_node = false;
    if (char* rn = drmGetRenderDeviceNameFromFd(fd.get())) {
        render_node = true;
        free(rn);
    }

    drmModeResPtr res = drmModeGetResources(fd.get());
    if (!res) {
        LOG_D("%s (%s): not a KMS device", path.c_str(), driver.c_str());
        return;
    }

    for (int i = 0; i < res->count_connectors; ++i) {
        drmModeConnectorPtr conn = drmModeGetConnector(fd.get(), res->connectors[i]);
        if (!conn) continue;

        MonitorDesc m;
        const char* type_name = drmModeGetConnectorTypeName(conn->connector_type);
        m.name = strfmt("%s-%u", type_name ? type_name : "Unknown", conn->connector_type_id);
        m.card = path.filename().string();
        m.card_path = path.string();
        m.driver = driver;
        m.render_node = render_node;
        m.connector_id = conn->connector_id;
        m.connector_type = conn->connector_type;
        m.connector_type_id = conn->connector_type_id;
        m.connected = conn->connection == DRM_MODE_CONNECTED;

        // As in Sunshine: connector -> encoder -> CRTC. Atomic drivers also expose CRTC_ID.
        if (conn->encoder_id) {
            if (drmModeEncoderPtr enc = drmModeGetEncoder(fd.get(), conn->encoder_id)) {
                m.crtc_id = enc->crtc_id;
                drmModeFreeEncoder(enc);
            }
        }
        DrmProps props(fd.get(), conn->connector_id, DRM_MODE_OBJECT_CONNECTOR);
        if (m.crtc_id == 0) {
            if (auto c = props.get("CRTC_ID")) m.crtc_id = static_cast<uint32_t>(*c);
        }
        if (auto edid_id = props.get("EDID"); edid_id && *edid_id) {
            if (drmModePropertyBlobPtr blob = drmModeGetPropertyBlob(fd.get(), static_cast<uint32_t>(*edid_id))) {
                m.description = edid_description(static_cast<const uint8_t*>(blob->data), blob->length);
                drmModeFreePropertyBlob(blob);
            }
        }
        if (auto hdr = props.get("HDR_OUTPUT_METADATA")) m.hdr = blob_hdr(fd.get(), *hdr);

        if (m.crtc_id) {
            for (int c = 0; c < res->count_crtcs; ++c)
                if (res->crtcs[c] == m.crtc_id) m.crtc_index = c;
            if (drmModeCrtcPtr crtc = drmModeGetCrtc(fd.get(), m.crtc_id)) {
                if (crtc->mode_valid) {
                    m.active = true;
                    m.width = crtc->mode.hdisplay;
                    m.height = crtc->mode.vdisplay;
                    m.refresh_mhz = mode_refresh_mhz(crtc->mode.clock, crtc->mode.htotal, crtc->mode.vtotal,
                                                     crtc->mode.flags);
                }
                drmModeFreeCrtc(crtc);
            }
        }
        drmModeFreeConnector(conn);
        out.push_back(std::move(m));
    }
    drmModeFreeResources(res);
}

}  // namespace

std::vector<MonitorDesc> enumerate_monitors() {
    std::vector<fs::path> cards;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/dev/dri", ec)) {
        const std::string n = e.path().filename().string();
        if (n.rfind("card", 0) == 0) cards.push_back(e.path());
    }
    // card0, card1, ..., card10 in numeric order.
    std::sort(cards.begin(), cards.end(), [](const fs::path& a, const fs::path& b) {
        return std::atoi(a.filename().c_str() + 4) < std::atoi(b.filename().c_str() + 4);
    });

    std::vector<MonitorDesc> out;
    for (const auto& c : cards) enumerate_card(c, out);

    // Default: the first active monitor on a real GPU (one with a render node); BMC and
    // simple framebuffer devices (mgag200, ast, simpledrm) come last.
    int best = -1;
    for (size_t i = 0; i < out.size(); ++i) {
        if (!out[i].active) continue;
        if (best < 0 || (out[i].render_node && !out[static_cast<size_t>(best)].render_node)) best = static_cast<int>(i);
    }
    if (best >= 0) out[static_cast<size_t>(best)].is_default = true;
    return out;
}

std::optional<MonitorDesc> select_monitor(const std::vector<MonitorDesc>& monitors, const std::string& sel,
                                          std::string& error) {
    if (sel.empty()) {
        for (const auto& m : monitors)
            if (m.is_default) return m;
        error = "no active monitor found on any /dev/dri/card*";
        return std::nullopt;
    }

    std::vector<const MonitorDesc*> hits;
    auto consider = [&](const MonitorDesc& m) {
        if (std::find(hits.begin(), hits.end(), &m) == hits.end()) hits.push_back(&m);
    };

    // "cardN:NAME" restricts the card.
    std::string card, name = sel;
    if (auto colon = sel.find(':'); colon != std::string::npos) {
        card = sel.substr(0, colon);
        name = sel.substr(colon + 1);
    }

    // Index into the list.
    if (card.empty() && !name.empty() && std::all_of(name.begin(), name.end(), ::isdigit)) {
        const size_t idx = static_cast<size_t>(std::stoul(name));
        if (idx < monitors.size()) consider(monitors[idx]);
    }
    for (const auto& m : monitors) {
        if (!card.empty() && m.card != card) continue;
        if (m.name == name || (!m.description.empty() && m.description == name)) consider(m);
    }
    // Sunshine-style aliases: TYPE-INDEX with any spelling of TYPE ("HDMI-1", "DP-2").
    if (hits.empty()) {
        if (auto dash = name.find_last_of('-'); dash != std::string::npos && dash + 1 < name.size()) {
            const uint32_t type = connector_type_from_name(name.substr(0, dash));
            const uint32_t index = static_cast<uint32_t>(std::atoi(name.c_str() + dash + 1));
            if (type != DRM_MODE_CONNECTOR_Unknown) {
                for (const auto& m : monitors) {
                    if (!card.empty() && m.card != card) continue;
                    if (m.connector_type == type && m.connector_type_id == index) consider(m);
                }
            }
        }
    }

    if (hits.empty()) {
        error = "no monitor matches '" + sel + "' (try --list)";
        return std::nullopt;
    }
    if (hits.size() > 1) {
        error = "'" + sel + "' matches more than one monitor; use CARD:NAME, e.g. " + hits[0]->card + ":" + hits[0]->name;
        return std::nullopt;
    }
    if (!hits[0]->active) {
        error = "monitor " + hits[0]->card + ":" + hits[0]->name + (hits[0]->connected ? " is off (no mode set)" : " is not connected");
        return std::nullopt;
    }
    return *hits[0];
}

}  // namespace kmscap
