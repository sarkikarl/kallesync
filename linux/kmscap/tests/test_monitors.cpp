// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
#include <gtest/gtest.h>

#include <cstring>

#include <xf86drmMode.h>

#include "monitors.h"

using namespace kmscap;

TEST(Monitors, ConnectorAliases) {
    EXPECT_EQ(connector_type_from_name("HDMI-A"), static_cast<uint32_t>(DRM_MODE_CONNECTOR_HDMIA));
    EXPECT_EQ(connector_type_from_name("HDMI"), static_cast<uint32_t>(DRM_MODE_CONNECTOR_HDMIA));
    EXPECT_EQ(connector_type_from_name("DP"), static_cast<uint32_t>(DRM_MODE_CONNECTOR_DisplayPort));
    EXPECT_EQ(connector_type_from_name("eDP"), static_cast<uint32_t>(DRM_MODE_CONNECTOR_eDP));
    EXPECT_EQ(connector_type_from_name("Meta"), static_cast<uint32_t>(DRM_MODE_CONNECTOR_VIRTUAL));
    EXPECT_EQ(connector_type_from_name("Unknown20"), 20u);
    EXPECT_EQ(connector_type_from_name("nonsense"), static_cast<uint32_t>(DRM_MODE_CONNECTOR_Unknown));
}

TEST(Monitors, RefreshRate) {
    // CEA 1080p60 and 1080p59.94.
    EXPECT_EQ(mode_refresh_mhz(148500, 2200, 1125, 0), 60000u);
    EXPECT_EQ(mode_refresh_mhz(148352, 2200, 1125, 0), 59940u);
    EXPECT_EQ(mode_refresh_mhz(0, 0, 0, 0), 0u);
}

TEST(Monitors, EdidName) {
    uint8_t e[128] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
    // Vendor "DEL" (D=4, E=5, L=12), product 0xa0b1.
    const uint16_t mfg = (4 << 10) | (5 << 5) | 12;
    e[8] = static_cast<uint8_t>(mfg >> 8);
    e[9] = static_cast<uint8_t>(mfg & 0xff);
    e[10] = 0xb1;
    e[11] = 0xa0;
    EXPECT_EQ(edid_description(e, sizeof(e)), "DEL a0b1");

    // Monitor name descriptor in the second slot.
    uint8_t* d = e + 72;
    d[3] = 0xfc;
    std::memcpy(d + 5, "DELL U2720Q\n ", 13);
    EXPECT_EQ(edid_description(e, sizeof(e)), "DELL U2720Q");

    EXPECT_EQ(edid_description(e, 64), "");
    e[0] = 1;
    EXPECT_EQ(edid_description(e, sizeof(e)), "");
}

namespace {
std::vector<MonitorDesc> sample_monitors() {
    std::vector<MonitorDesc> v(3);
    v[0].name = "VGA-1"; v[0].card = "card0"; v[0].connector_type = DRM_MODE_CONNECTOR_VGA; v[0].connector_type_id = 1;
    v[0].active = true; v[0].render_node = false;
    v[1].name = "HDMI-A-1"; v[1].card = "card2"; v[1].connector_type = DRM_MODE_CONNECTOR_HDMIA; v[1].connector_type_id = 1;
    v[1].active = true; v[1].render_node = true; v[1].is_default = true; v[1].description = "LG TV";
    v[2].name = "DP-1"; v[2].card = "card2"; v[2].connector_type = DRM_MODE_CONNECTOR_DisplayPort; v[2].connector_type_id = 1;
    v[2].connected = true; v[2].active = false;
    return v;
}
}  // namespace

TEST(Monitors, Selection) {
    const auto ms = sample_monitors();
    std::string err;
    EXPECT_EQ(select_monitor(ms, "", err)->name, "HDMI-A-1");
    EXPECT_EQ(select_monitor(ms, "VGA-1", err)->card, "card0");
    EXPECT_EQ(select_monitor(ms, "card2:HDMI-A-1", err)->name, "HDMI-A-1");
    EXPECT_EQ(select_monitor(ms, "HDMI-1", err)->name, "HDMI-A-1");  // Sunshine-style alias
    EXPECT_EQ(select_monitor(ms, "LG TV", err)->name, "HDMI-A-1");
    EXPECT_EQ(select_monitor(ms, "0", err)->name, "VGA-1");
    EXPECT_FALSE(select_monitor(ms, "DP-1", err));
    EXPECT_NE(err.find("is off"), std::string::npos);
    EXPECT_FALSE(select_monitor(ms, "DP-7", err));
    EXPECT_FALSE(select_monitor(ms, "card0:HDMI-A-1", err));
}
