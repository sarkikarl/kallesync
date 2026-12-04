// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/graphics.cpp (egl::make_display, egl::make_ctx, get_plane,
// surface_descriptor_to_egl_attribs, import_source). Copyright (C) LizardByte and the
// Sunshine contributors. Licensed under GPL-3.0-only.
//
// GPU compositing with EGL + OpenGL ES 2 on a GBM device. Works the same on NVIDIA
// (nvidia-drm GBM backend), AMD and Intel (Mesa): framebuffers of any layout the driver
// understands (tiled, compressed) are imported with their DRM modifier and drawn into a
// buffer we own, so the CPU never touches pixels on the DMA-BUF path.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include "scanout.h"
#include "util.h"

struct gbm_device;
struct gbm_bo;

namespace kmscap {

class Gpu {
public:
    // drm_fd: a render node (or card) of the GPU. Not owned; must outlive the Gpu.
    static std::unique_ptr<Gpu> create(int drm_fd, std::string& err);
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    bool can_export_dmabuf() const { return gbm_ != nullptr; }
    // False when the driver can sample linear XRGB8888 but not draw into it (NVIDIA), so only
    // tiled DMA-BUF output is possible.
    bool linear_renderable();
    const std::string& description() const { return description_; }

    // An output buffer: a GL framebuffer backed either by a GBM buffer exported as a
    // DMA-BUF, or by a plain RGBA texture that is read back into shared memory.
    struct Target {
        uint32_t width = 0, height = 0;
        gbm_bo* bo = nullptr;
        EGLImage image = EGL_NO_IMAGE;
        GLuint tex = 0, fbo = 0;
        Fd fd;                 // DMA-BUF (bo targets only)
        uint32_t stride = 0, offset = 0;
        uint64_t modifier = 0;
        uint64_t size = 0;
        bool swap_rb = false;  // texture targets: write B,G,R,A so readback bytes are B,G,R,X
    };
    bool create_dmabuf_target(uint32_t w, uint32_t h, bool allow_tiled, Target& t, std::string& err);
    bool create_texture_target(uint32_t w, uint32_t h, Target& t, std::string& err);
    void destroy_target(Target& t);

    // Draws the scanout (all layers, then the cursor) into the target and waits for the GPU
    // to finish.
    bool draw(const Scanout& s, Target& t, bool draw_cursor, std::string& err);
    // Texture targets only: reads width*height pixels, rows of width*4 bytes, into dst.
    bool read_pixels(Target& t, uint8_t* dst, std::string& err);

    // ---- test source (synthetic reader, gpu mode) ----------------------------------------
    // A buffer in the given format, using a non-linear modifier when the driver has one, so
    // the import path is exercised the way a real scanout buffer would be.
    struct SourceBuffer {
        gbm_bo* bo = nullptr;
        EGLImage image = EGL_NO_IMAGE;
        GLuint tex = 0, fbo = 0;
        uint32_t width = 0, height = 0, fourcc = 0;
        uint64_t modifier = 0;
        int planes = 0;
        std::array<Fd, 4> fds;
        std::array<uint32_t, 4> offsets{}, pitches{};
    };
    bool create_source_buffer(uint32_t w, uint32_t h, uint32_t fourcc, SourceBuffer& b, std::string& err);
    void destroy_source_buffer(SourceBuffer& b);
    struct Rect {
        int32_t x, y, w, h;
        uint8_t r, g, b;
    };
    bool fill_rects(SourceBuffer& b, const std::vector<Rect>& rects);

private:
    Gpu() = default;
    bool init(int drm_fd, std::string& err);
    bool make_current();  // several Gpus may share a thread (test source + compositor)

    struct Import {
        uint32_t fb_id = 0;
        uint64_t inode = 0;
        EGLImage image = EGL_NO_IMAGE;
        GLuint tex = 0;
        GLenum target = GL_TEXTURE_2D;
        Fd keep;  // holds the DMA-BUF (and so its inode) while cached
        uint64_t last_used = 0;
    };
    Import* import(const FbDesc& fb, std::string& err);
    void evict_imports();
    EGLImage create_image(const FbDesc& fb, std::string& err);
    EGLImage create_image(uint32_t w, uint32_t h, uint32_t fourcc, uint64_t modifier, int planes, const int* fds,
                          const uint32_t* offsets, const uint32_t* pitches, std::string& err);
    bool bind_fbo(GLuint tex, GLuint& fbo, std::string& err);
    void draw_quad(GLuint tex, GLenum target, const std::array<float, 9>& texm, int32_t dx, int32_t dy, uint32_t dw,
                   uint32_t dh, uint32_t out_w, uint32_t out_h, bool swap_rb, bool opaque, Blend blend, float alpha,
                   bool nearest);
    bool build_programs(std::string& err);
    std::vector<uint64_t> modifiers_for(uint32_t fourcc, bool include_external);

    int fd_ = -1;
    gbm_device* gbm_ = nullptr;
    EGLDisplay display_ = EGL_NO_DISPLAY;
    bool terminate_display_ = false;
    EGLContext ctx_ = EGL_NO_CONTEXT;
    bool have_modifiers_ = false;
    bool have_external_ = false;
    int linear_renderable_ = -1;  // -1 unknown, 0 no, 1 yes
    std::string description_;

    struct Program {
        GLuint prog = 0;
        GLint u_dst = -1, u_tex = -1, u_sampler = -1, u_swap = -1, u_opaque = -1, u_premul = -1, u_alpha = -1;
    };
    Program prog_2d_, prog_ext_;
    GLuint vbo_ = 0;

    std::vector<std::unique_ptr<Import>> imports_;
    uint64_t draw_count_ = 0;

    GLuint cursor_tex_ = 0;
    uint64_t cursor_serial_ = ~0ull;

    // Extension entry points.
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target_texture_ = nullptr;
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC query_modifiers_ = nullptr;
};

// True if a DRM format carries a meaningful alpha channel.
bool fourcc_has_alpha(uint32_t fourcc);
// True for YUV formats (must be sampled through GL_TEXTURE_EXTERNAL_OES).
bool fourcc_is_yuv(uint32_t fourcc);

}  // namespace kmscap
