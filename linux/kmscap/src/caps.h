// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/kmsgrab.cpp, class cap_sys_admin. Copyright (C) LizardByte and the
// Sunshine contributors. Licensed under GPL-3.0-only.
//
// Linux capabilities. drmModeGetFB2() only returns buffer handles to the DRM master (the
// compositor) or to a caller with CAP_SYS_ADMIN, so that is the one capability kmscap needs.
// It is kept in the permitted set and raised into the effective set only around those calls.
#pragma once

namespace kmscap::caps {

// Call once in main() before any thread starts. Drops every capability except
// CAP_SYS_ADMIN from all sets, and clears CAP_SYS_ADMIN from the effective set.
// Returns true if CAP_SYS_ADMIN is permitted (file capability, or running as root).
bool init();

bool have_sys_admin();

// Raises CAP_SYS_ADMIN in the calling thread for the lifetime of the object.
class ScopedSysAdmin {
public:
    ScopedSysAdmin();
    ~ScopedSysAdmin();
    ScopedSysAdmin(const ScopedSysAdmin&) = delete;
    ScopedSysAdmin& operator=(const ScopedSysAdmin&) = delete;

private:
    bool raised_ = false;
};

}  // namespace kmscap::caps
