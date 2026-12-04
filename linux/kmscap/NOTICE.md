# Notices

## kmscap

Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)

The kmscap server is free software. You can redistribute it and/or modify it under the terms of the GNU General Public License, version 3 only (GPL-3.0-only), as published by the Free Software Foundation. See [LICENSE](LICENSE). This covers everything in this folder except the MIT parts listed below.

## Code from Sunshine

Parts of the server are derived from the Linux KMS capture in Sunshine.

- Project: Sunshine, https://github.com/LizardByte/Sunshine
- Copyright (C) LizardByte and the Sunshine contributors
- License: GNU General Public License, version 3 only (GPL-3.0-only), as declared by the project
- Version used: commit `0bab14ba94ff6a0cda3ed68fb42ceee2975e45b4` (2026-12-03)

Sunshine's source files carry no per-file copyright lines. The attribution above names the project's maintainers and contributors as the copyright holders. Each kmscap file that contains code derived from Sunshine says so in its header, naming the Sunshine file and functions:

| kmscap file | Derived from Sunshine |
|---|---|
| `src/caps.h`, `src/caps.cpp` | `src/platform/linux/kmsgrab.cpp`: class `cap_sys_admin` |
| `src/kms_reader.cpp` | `src/platform/linux/kmsgrab.cpp`: `wrapper_fb`, `card_t::init`, `card_t::fb`, `card_t::handleFD`, `card_t::plane_props`, `display_t::init`, `display_t::update_cursor`, `display_t::refresh`, `empty_plane_timer` |
| `src/monitors.h`, `src/monitors.cpp` | `src/platform/linux/kmsgrab.cpp`: `from_view`, `card_t::monitors`, `enumerate_kms_displays` |
| `src/pixel.h`, `src/pixel.cpp` | `src/platform/linux/kmsgrab.cpp`: `is_cursor_32bpp_format`, `convert_pixel_to_argb8888`, `display_ram_t::blend_cursor` |
| `src/cpu_compose.cpp` | `src/platform/linux/kmsgrab.cpp`: the mapping fallback and `DMA_BUF_IOCTL_SYNC` bracketing of `display_t::update_cursor` |
| `src/gpu.h`, `src/gpu.cpp` | `src/platform/linux/graphics.cpp`: `egl::make_display`, `egl::make_ctx`, `get_plane`, `surface_descriptor_to_egl_attribs`, `import_source` |

What kmscap changes compared with Sunshine:
- It runs as its own process and serves frames to local clients instead of encoding them.
- It composites every plane on the CRTC, not only the primary plane and the cursor.
- It paces capture with vblank events and timestamps every frame.
- It hands out its own buffers as DMA-BUFs or shared memory.
- It handles no input.

## MIT-licensed parts

These parts contain no code from the kmscap server or from Sunshine:

| Part | License file |
|---|---|
| `protocol/` (`kmscap_protocol.h`, `kmscap_ipc.h`): everything a client needs | [protocol/LICENSE](protocol/LICENSE) |
| `client/` (`kmscap-client`) | [client/LICENSE](client/LICENSE) |
| `tests/e2e.sh` and `tools/check_license_boundary.sh` | MIT through their SPDX headers |

`kmscap-client` also compiles KalleSync's `linux/frameComp.cpp`, which is MIT under KalleSync's own [LICENSE](../../LICENSE). `tools/check_license_boundary.sh` runs as a test and fails the build if the client ever includes a GPL header or contains a server symbol.

## Libraries

| Library | Used by | License |
|---|---|---|
| libdrm | server | MIT |
| GBM, EGL, OpenGL ES (Mesa, or the NVIDIA driver's own) | server | MIT (Mesa); the NVIDIA driver is proprietary and is used as a system library |
| libcap | server | BSD-3-Clause or GPL-2.0-only |
| libjpeg-turbo (TurboJPEG) | client | IJG, BSD-3-Clause and zlib |
| GoogleTest | unit tests only | BSD-3-Clause |
