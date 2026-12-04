// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/kmsgrab.cpp (from_view, card_t::monitors, enumerate_kms_displays).
// Copyright (C) LizardByte and the Sunshine contributors. Licensed under GPL-3.0-only.
//
// Finding monitors: every connector on every /dev/dri/card*, with its CRTC, mode, EDID name
// and HDR state. None of this needs CAP_SYS_ADMIN.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kmscap {

struct MonitorDesc {
    std::string name;         // "HDMI-A-1": connector type name + connector_type_id
    std::string description;  // from EDID, may be empty
    std::string card;         // "card1"
    std::string card_path;    // "/dev/dri/card1"
    std::string driver;       // "nvidia-drm", "amdgpu", "i915", ...
    uint32_t connector_id = 0;
    uint32_t connector_type = 0;
    uint32_t connector_type_id = 0;
    uint32_t crtc_id = 0;
    int crtc_index = -1;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t refresh_mhz = 0;
    bool connected = false;
    bool active = false;  // has a CRTC with a valid mode
    bool hdr = false;     // HDR_OUTPUT_METADATA says PQ or HLG
    bool render_node = false;  // the card has a render node (a real GPU, not a BMC/simple display)
    bool is_default = false;
};

std::vector<MonitorDesc> enumerate_monitors();

// Picks a monitor. Accepted forms: "" (default), "HDMI-A-1", "card1:HDMI-A-1", Sunshine-style
// aliases such as "HDMI-1" or "DP-2", an EDID name, or a list index "0", "1", ...
// Only active monitors are returned.
std::optional<MonitorDesc> select_monitor(const std::vector<MonitorDesc>& monitors, const std::string& selector,
                                          std::string& error);

// Connector type from a name like "HDMI-A", "DP" or "eDP" (Sunshine's from_view).
// Returns 0 (DRM_MODE_CONNECTOR_Unknown) if not known.
uint32_t connector_type_from_name(const std::string& name);

// EDID monitor name (descriptor 0xFC), else "MFG xxxx" from the vendor/product id.
std::string edid_description(const uint8_t* edid, size_t len);

// Drops DRM master if opening the card made us master (nobody else held it).
void release_master(int fd);

// Refresh rate of a DRM mode in millihertz.
uint32_t mode_refresh_mhz(uint32_t clock_khz, uint16_t htotal, uint16_t vtotal, uint32_t flags);

}  // namespace kmscap
