// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/kmsgrab.cpp, class cap_sys_admin. Copyright (C) LizardByte and the
// Sunshine contributors. Licensed under GPL-3.0-only.
#include "caps.h"

#include <atomic>
#include <cerrno>
#include <cstring>

#include <sys/capability.h>
#include <sys/prctl.h>

#include "util.h"

namespace kmscap::caps {

namespace {
std::atomic<bool> g_permitted{false};
}

bool init() {
    cap_t caps = cap_get_proc();
    if (!caps) {
        LOG_W("cap_get_proc failed: %s", std::strerror(errno));
        return false;
    }
    cap_flag_value_t permitted = CAP_CLEAR;
    cap_get_flag(caps, CAP_SYS_ADMIN, CAP_PERMITTED, &permitted);
    cap_free(caps);

    // Keep only CAP_SYS_ADMIN, and only in the permitted set.
    cap_t want = cap_init();  // all clear
    const cap_value_t sys_admin = CAP_SYS_ADMIN;
    if (permitted == CAP_SET) cap_set_flag(want, CAP_PERMITTED, 1, &sys_admin, CAP_SET);
    if (cap_set_proc(want) != 0) LOG_W("could not drop capabilities: %s", std::strerror(errno));
    cap_free(want);

    // Ambient and bounding sets: nothing we start should inherit anything.
    prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0);
    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

    g_permitted = (permitted == CAP_SET);
    return g_permitted;
}

bool have_sys_admin() { return g_permitted; }

// From Sunshine's cap_sys_admin: set the effective flag on construction, clear it after.
ScopedSysAdmin::ScopedSysAdmin() {
    if (!g_permitted) return;
    cap_t caps = cap_get_proc();
    if (!caps) return;
    const cap_value_t sys_admin = CAP_SYS_ADMIN;
    if (cap_set_flag(caps, CAP_EFFECTIVE, 1, &sys_admin, CAP_SET) == 0 && cap_set_proc(caps) == 0) {
        raised_ = true;
    } else {
        LOG_E("failed to raise CAP_SYS_ADMIN: %s", std::strerror(errno));
    }
    cap_free(caps);
}

ScopedSysAdmin::~ScopedSysAdmin() {
    if (!raised_) return;
    cap_t caps = cap_get_proc();
    if (!caps) return;
    const cap_value_t sys_admin = CAP_SYS_ADMIN;
    if (cap_set_flag(caps, CAP_EFFECTIVE, 1, &sys_admin, CAP_CLEAR) != 0 || cap_set_proc(caps) != 0) {
        LOG_E("failed to drop CAP_SYS_ADMIN: %s", std::strerror(errno));
    }
    cap_free(caps);
}

}  // namespace kmscap::caps
