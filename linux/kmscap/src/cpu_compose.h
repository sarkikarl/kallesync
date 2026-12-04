// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// CPU fallback: for linear framebuffers on devices without a usable EGL (BMC displays such as
// mgag200/ast, simpledrm, some VMs). Copies the visible planes into a B,G,R,X buffer and
// blends the cursor. Planes that need scaling, rotation, blending or detiling are skipped.
#pragma once

#include <cstdint>
#include <string>

#include "scanout.h"

namespace kmscap {

// kms_fd is used to map dumb buffers whose DMA-BUF cannot be mmapped (-1 if none).
bool cpu_compose(const Scanout& s, int kms_fd, uint8_t* dst, uint32_t width, uint32_t height, uint32_t stride,
                 bool draw_cursor, std::string& err);

}  // namespace kmscap
