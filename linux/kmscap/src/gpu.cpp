// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
// Portions derived from Sunshine (https://github.com/LizardByte/Sunshine),
// src/platform/linux/graphics.cpp (egl::make_display, egl::make_ctx, get_plane,
// surface_descriptor_to_egl_attribs, import_source). Copyright (C) LizardByte and the
// Sunshine contributors. Licensed under GPL-3.0-only.
#include "gpu.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include <drm_fourcc.h>
#include <fcntl.h>
#include <gbm.h>
#include <poll.h>
#include <unistd.h>
#include <xf86drm.h>

#include "pixel.h"

namespace kmscap {

bool fourcc_has_alpha(uint32_t f) {
    switch (f) {
        case DRM_FORMAT_ARGB8888: case DRM_FORMAT_ABGR8888: case DRM_FORMAT_RGBA8888: case DRM_FORMAT_BGRA8888:
        case DRM_FORMAT_ARGB2101010: case DRM_FORMAT_ABGR2101010: case DRM_FORMAT_RGBA1010102:
        case DRM_FORMAT_BGRA1010102: case DRM_FORMAT_ARGB16161616F: case DRM_FORMAT_ABGR16161616F:
        case DRM_FORMAT_ARGB16161616: case DRM_FORMAT_ABGR16161616: case DRM_FORMAT_ARGB1555:
        case DRM_FORMAT_ABGR1555: case DRM_FORMAT_ARGB4444: case DRM_FORMAT_ABGR4444: case DRM_FORMAT_AYUV:
            return true;
        default:
            return false;
    }
}

bool fourcc_is_yuv(uint32_t f) {
    switch (f) {
        case DRM_FORMAT_NV12: case DRM_FORMAT_NV21: case DRM_FORMAT_NV16: case DRM_FORMAT_NV61:
        case DRM_FORMAT_NV24: case DRM_FORMAT_NV42: case DRM_FORMAT_P010: case DRM_FORMAT_P012:
        case DRM_FORMAT_P016: case DRM_FORMAT_YUV420: case DRM_FORMAT_YVU420: case DRM_FORMAT_YUV422:
        case DRM_FORMAT_YVU422: case DRM_FORMAT_YUV444: case DRM_FORMAT_YVU444: case DRM_FORMAT_YUYV:
        case DRM_FORMAT_YVYU: case DRM_FORMAT_UYVY: case DRM_FORMAT_VYUY: case DRM_FORMAT_AYUV:
        case DRM_FORMAT_XYUV8888: case DRM_FORMAT_Y210: case DRM_FORMAT_Y410: case DRM_FORMAT_Y412:
        case DRM_FORMAT_Y416:
            return true;
        default:
            return false;
    }
}

namespace {

bool has_ext(const char* list, const char* name) {
    if (!list) return false;
    const size_t n = std::strlen(name);
    for (const char* p = list; (p = std::strstr(p, name)) != nullptr; p += n) {
        const bool start = p == list || p[-1] == ' ';
        const bool end = p[n] == ' ' || p[n] == 0;
        if (start && end) return true;
    }
    return false;
}

std::string egl_err() { return strfmt("EGL error 0x%x", eglGetError()); }

void drain_gl_errors() {
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {
    }
}

// Sunshine's get_plane(): EGL attribute names for DMA-BUF plane i.
struct PlaneAttr {
    EGLAttrib fd, offset, pitch, lo, hi;
};
PlaneAttr plane_attr(int i) {
    switch (i) {
        case 0: return {EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE0_PITCH_EXT,
                        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT};
        case 1: return {EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
                        EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT};
        case 2: return {EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE2_PITCH_EXT,
                        EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT};
        default: return {EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT,
                         EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT};
    }
}

const char* kVertexShader = R"(
attribute vec2 a_pos;
uniform vec4 u_dst;
uniform mat3 u_tex;
varying vec2 v_tc;
void main() {
    v_tc = (u_tex * vec3(a_pos, 1.0)).xy;
    gl_Position = vec4(mix(u_dst.xy, u_dst.zw, a_pos), 0.0, 1.0);
}
)";

// Highp matters: at 4K, mediump texture coordinates are too coarse to hit texel centres.
const char* kFragmentBody = R"(
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
varying vec2 v_tc;
uniform SAMPLER u_sampler;
uniform float u_swap;
uniform float u_opaque;
uniform float u_premul;
uniform float u_alpha;
void main() {
    vec4 c = texture2D(u_sampler, v_tc);
    if (u_opaque > 0.5) c.a = 1.0;
    if (u_premul > 0.5) c *= u_alpha; else c.a *= u_alpha;
    if (u_swap > 0.5) c = c.bgra;
    gl_FragColor = c;
}
)";

GLuint compile(GLenum type, const std::string& src, std::string& err) {
    GLuint s = glCreateShader(type);
    const char* p = src.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {0};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        err = std::string("shader compile failed: ") + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

}  // namespace

std::unique_ptr<Gpu> Gpu::create(int drm_fd, std::string& err) {
    std::unique_ptr<Gpu> g(new Gpu());
    if (!g->init(drm_fd, err)) return nullptr;
    return g;
}

bool Gpu::init(int drm_fd, std::string& err) {
    fd_ = drm_fd;
    gbm_ = gbm_create_device(drm_fd);
    if (!gbm_) LOG_W("gbm_create_device failed; DMA-BUF output is not available on this GPU");

    const char* client_exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);

    // Sunshine's egl::make_display(), GBM platform.
    if (gbm_ && (has_ext(client_exts, "EGL_KHR_platform_gbm") || has_ext(client_exts, "EGL_MESA_platform_gbm"))) {
        display_ = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm_, nullptr);
        if (display_ != EGL_NO_DISPLAY && !eglInitialize(display_, nullptr, nullptr)) {
            LOG_W("EGL on GBM failed to initialise (%s); trying the EGL device platform", egl_err().c_str());
            display_ = EGL_NO_DISPLAY;
        } else if (display_ != EGL_NO_DISPLAY) {
            terminate_display_ = true;
        }
    }

    // Fallback: EGL device platform, matched to our DRM device.
    if (display_ == EGL_NO_DISPLAY && has_ext(client_exts, "EGL_EXT_platform_device")) {
        auto query_devices = reinterpret_cast<PFNEGLQUERYDEVICESEXTPROC>(eglGetProcAddress("eglQueryDevicesEXT"));
        auto query_string = reinterpret_cast<PFNEGLQUERYDEVICESTRINGEXTPROC>(eglGetProcAddress("eglQueryDeviceStringEXT"));
        char* primary = drmGetPrimaryDeviceNameFromFd(drm_fd);
        char* render = drmGetRenderDeviceNameFromFd(drm_fd);
        EGLDeviceEXT devices[16];
        EGLint count = 0;
        if (query_devices && query_string && query_devices(16, devices, &count)) {
            for (EGLint i = 0; i < count && display_ == EGL_NO_DISPLAY; ++i) {
                const char* dev_exts = query_string(devices[i], EGL_EXTENSIONS);
                const char* file = has_ext(dev_exts, "EGL_EXT_device_drm") ? query_string(devices[i], EGL_DRM_DEVICE_FILE_EXT) : nullptr;
                const char* rfile = has_ext(dev_exts, "EGL_EXT_device_drm_render_node")
                                        ? query_string(devices[i], EGL_DRM_RENDER_NODE_FILE_EXT)
                                        : nullptr;
                const bool match = (file && primary && std::strcmp(file, primary) == 0) ||
                                   (rfile && render && std::strcmp(rfile, render) == 0);
                if (!match) continue;
                EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
                if (d != EGL_NO_DISPLAY && eglInitialize(d, nullptr, nullptr)) display_ = d;
            }
        }
        free(primary);
        free(render);
        // Device displays are shared per process; never terminate them.
        terminate_display_ = false;
    }
    if (display_ == EGL_NO_DISPLAY) {
        err = "could not open an EGL display for this GPU (" + egl_err() + ")";
        return false;
    }

    EGLint major = 0, minor = 0;
    eglInitialize(display_, &major, &minor);
    const char* exts = eglQueryString(display_, EGL_EXTENSIONS);
    if (major < 1 || (major == 1 && minor < 5)) {
        err = strfmt("EGL %d.%d is too old (need 1.5)", major, minor);
        return false;
    }
    for (const char* need : {"EGL_EXT_image_dma_buf_import", "EGL_KHR_surfaceless_context"}) {
        if (!has_ext(exts, need)) {
            err = std::string("EGL is missing ") + need;
            return false;
        }
    }
    have_modifiers_ = has_ext(exts, "EGL_EXT_image_dma_buf_import_modifiers");
    if (have_modifiers_)
        query_modifiers_ = reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(eglGetProcAddress("eglQueryDmaBufModifiersEXT"));

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        err = "eglBindAPI(GLES) failed: " + egl_err();
        return false;
    }
    EGLConfig config = EGL_NO_CONFIG_KHR;
    if (!has_ext(exts, "EGL_KHR_no_config_context")) {
        const EGLint attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
        EGLint n = 0;
        if (!eglChooseConfig(display_, attrs, &config, 1, &n) || n < 1) {
            err = "no GLES2 EGL config: " + egl_err();
            return false;
        }
    }
    // As in Sunshine's make_ctx(): ask for a high-priority context where supported, so
    // capture is not starved by a busy game. Fall back to a normal one if refused.
    if (has_ext(exts, "EGL_IMG_context_priority")) {
        const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_CONTEXT_PRIORITY_LEVEL_IMG,
                                EGL_CONTEXT_PRIORITY_HIGH_IMG, EGL_NONE};
        ctx_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, attrs);
    }
    if (ctx_ == EGL_NO_CONTEXT) {
        const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        ctx_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, attrs);
    }
    if (ctx_ == EGL_NO_CONTEXT) {
        err = "eglCreateContext failed: " + egl_err();
        return false;
    }
    if (!eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_)) {
        err = "eglMakeCurrent failed: " + egl_err();
        return false;
    }

    const char* gl_exts = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (!has_ext(gl_exts, "GL_OES_EGL_image")) {
        err = "GL_OES_EGL_image is not supported";
        return false;
    }
    have_external_ = has_ext(gl_exts, "GL_OES_EGL_image_external");
    image_target_texture_ =
        reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (!image_target_texture_) {
        err = "glEGLImageTargetTexture2DOES is not available";
        return false;
    }

    description_ = strfmt("%s / %s / %s%s", eglQueryString(display_, EGL_VENDOR),
                          reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                          reinterpret_cast<const char*>(glGetString(GL_VERSION)), terminate_display_ ? " (GBM)" : " (EGL device)");

    if (!build_programs(err)) return false;
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    drain_gl_errors();
    return true;
}

bool Gpu::build_programs(std::string& err) {
    auto build = [&](Program& p, bool external) -> bool {
        std::string fs;
        if (external) fs = "#extension GL_OES_EGL_image_external : require\n#define SAMPLER samplerExternalOES\n";
        else fs = "#define SAMPLER sampler2D\n";
        fs += kFragmentBody;
        GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader, err);
        if (!vs) return false;
        GLuint f = compile(GL_FRAGMENT_SHADER, fs, err);
        if (!f) {
            glDeleteShader(vs);
            return false;
        }
        p.prog = glCreateProgram();
        glAttachShader(p.prog, vs);
        glAttachShader(p.prog, f);
        glBindAttribLocation(p.prog, 0, "a_pos");
        glLinkProgram(p.prog);
        glDeleteShader(vs);
        glDeleteShader(f);
        GLint ok = 0;
        glGetProgramiv(p.prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024] = {0};
            glGetProgramInfoLog(p.prog, sizeof(log), nullptr, log);
            err = std::string("program link failed: ") + log;
            return false;
        }
        p.u_dst = glGetUniformLocation(p.prog, "u_dst");
        p.u_tex = glGetUniformLocation(p.prog, "u_tex");
        p.u_sampler = glGetUniformLocation(p.prog, "u_sampler");
        p.u_swap = glGetUniformLocation(p.prog, "u_swap");
        p.u_opaque = glGetUniformLocation(p.prog, "u_opaque");
        p.u_premul = glGetUniformLocation(p.prog, "u_premul");
        p.u_alpha = glGetUniformLocation(p.prog, "u_alpha");
        return true;
    };
    if (!build(prog_2d_, false)) return false;
    if (have_external_ && !build(prog_ext_, true)) {
        LOG_W("external-texture shader failed (%s); YUV planes will not be captured", err.c_str());
        have_external_ = false;
        err.clear();
    }
    const GLfloat quad[] = {0, 0, 1, 0, 0, 1, 1, 1};
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    return true;
}

Gpu::~Gpu() {
    if (display_ != EGL_NO_DISPLAY && ctx_ != EGL_NO_CONTEXT) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_);
        for (auto& imp : imports_) {
            glDeleteTextures(1, &imp->tex);
            eglDestroyImage(display_, imp->image);
        }
        imports_.clear();
        if (cursor_tex_) glDeleteTextures(1, &cursor_tex_);
        if (vbo_) glDeleteBuffers(1, &vbo_);
        if (prog_2d_.prog) glDeleteProgram(prog_2d_.prog);
        if (prog_ext_.prog) glDeleteProgram(prog_ext_.prog);
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display_, ctx_);
    }
    if (display_ != EGL_NO_DISPLAY && terminate_display_) eglTerminate(display_);
    eglReleaseThread();
    if (gbm_) gbm_device_destroy(gbm_);
}

bool Gpu::make_current() {
    if (eglGetCurrentContext() == ctx_) return true;
    return eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_) == EGL_TRUE;
}

bool Gpu::linear_renderable() {
    if (linear_renderable_ < 0) {
        // Drivers without the modifier query get the benefit of the doubt: the allocation and
        // FBO checks still catch a refusal.
        const auto all = modifiers_for(DRM_FORMAT_XRGB8888, true);
        const auto renderable = modifiers_for(DRM_FORMAT_XRGB8888, false);
        const auto has_linear = [](const std::vector<uint64_t>& v) {
            for (uint64_t m : v)
                if (m == DRM_FORMAT_MOD_LINEAR) return true;
            return false;
        };
        linear_renderable_ = (has_linear(all) && !has_linear(renderable)) ? 0 : 1;
    }
    return linear_renderable_ == 1;
}

std::vector<uint64_t> Gpu::modifiers_for(uint32_t fourcc, bool include_external) {
    std::vector<uint64_t> out;
    if (!query_modifiers_) return out;
    EGLint n = 0;
    if (!query_modifiers_(display_, static_cast<EGLint>(fourcc), 0, nullptr, nullptr, &n) || n <= 0) return out;
    std::vector<EGLuint64KHR> mods(static_cast<size_t>(n));
    std::vector<EGLBoolean> ext(static_cast<size_t>(n));
    if (!query_modifiers_(display_, static_cast<EGLint>(fourcc), n, mods.data(), ext.data(), &n)) return out;
    for (EGLint i = 0; i < n; ++i)
        if (include_external || !ext[static_cast<size_t>(i)]) out.push_back(mods[static_cast<size_t>(i)]);
    return out;
}

// Sunshine's surface_descriptor_to_egl_attribs() + import_source().
EGLImage Gpu::create_image(uint32_t w, uint32_t h, uint32_t fourcc, uint64_t modifier, int planes, const int* fds,
                           const uint32_t* offsets, const uint32_t* pitches, std::string& err) {
    const bool explicit_mod = modifier != DRM_FORMAT_MOD_INVALID;
    if (explicit_mod && modifier != DRM_FORMAT_MOD_LINEAR && !have_modifiers_) {
        err = "framebuffer uses modifier " + modifier_name(modifier) +
              " but EGL_EXT_image_dma_buf_import_modifiers is not supported";
        return EGL_NO_IMAGE;
    }
    std::vector<EGLAttrib> a = {EGL_WIDTH, static_cast<EGLAttrib>(w), EGL_HEIGHT, static_cast<EGLAttrib>(h),
                                EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLAttrib>(fourcc)};
    for (int i = 0; i < planes; ++i) {
        if (fds[i] < 0) continue;
        const PlaneAttr pa = plane_attr(i);
        a.insert(a.end(), {pa.fd, fds[i], pa.offset, static_cast<EGLAttrib>(offsets[i]), pa.pitch,
                           static_cast<EGLAttrib>(pitches[i])});
        if (explicit_mod && have_modifiers_) {
            a.insert(a.end(), {pa.lo, static_cast<EGLAttrib>(modifier & 0xffffffffu), pa.hi,
                               static_cast<EGLAttrib>(modifier >> 32)});
        }
    }
    a.push_back(EGL_NONE);
    EGLImage img = eglCreateImage(display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, a.data());
    if (img == EGL_NO_IMAGE) {
        err = strfmt("cannot import %ux%u %s %s as EGLImage (%s)", w, h, fourcc_name(fourcc).c_str(),
                     modifier_name(modifier).c_str(), egl_err().c_str());
    }
    return img;
}

EGLImage Gpu::create_image(const FbDesc& fb, std::string& err) {
    int fds[4] = {-1, -1, -1, -1};
    for (int i = 0; i < fb.planes; ++i) fds[i] = fb.fds[static_cast<size_t>(i)].get();
    if (!fourcc_is_yuv(fb.fourcc)) {
        return create_image(fb.width, fb.height, fb.fourcc, fb.modifier, fb.planes, fds, fb.offsets.data(),
                            fb.pitches.data(), err);
    }
    // YUV: same, plus the colour space hints from the plane properties.
    const bool explicit_mod = fb.modifier != DRM_FORMAT_MOD_INVALID && have_modifiers_;
    std::vector<EGLAttrib> a = {EGL_WIDTH, static_cast<EGLAttrib>(fb.width), EGL_HEIGHT,
                                static_cast<EGLAttrib>(fb.height), EGL_LINUX_DRM_FOURCC_EXT,
                                static_cast<EGLAttrib>(fb.fourcc)};
    for (int i = 0; i < fb.planes; ++i) {
        const PlaneAttr pa = plane_attr(i);
        a.insert(a.end(), {pa.fd, fds[i], pa.offset, static_cast<EGLAttrib>(fb.offsets[static_cast<size_t>(i)]), pa.pitch,
                           static_cast<EGLAttrib>(fb.pitches[static_cast<size_t>(i)])});
        if (explicit_mod) {
            a.insert(a.end(), {pa.lo, static_cast<EGLAttrib>(fb.modifier & 0xffffffffu), pa.hi,
                               static_cast<EGLAttrib>(fb.modifier >> 32)});
        }
    }
    const EGLAttrib space = fb.color_encoding == 1 ? EGL_ITU_REC709_EXT : fb.color_encoding == 2 ? EGL_ITU_REC2020_EXT : EGL_ITU_REC601_EXT;
    a.insert(a.end(), {EGL_YUV_COLOR_SPACE_HINT_EXT, space, EGL_SAMPLE_RANGE_HINT_EXT,
                       fb.color_range ? EGL_YUV_FULL_RANGE_EXT : EGL_YUV_NARROW_RANGE_EXT, EGL_NONE});
    EGLImage img = eglCreateImage(display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, a.data());
    if (img == EGL_NO_IMAGE) err = strfmt("cannot import YUV %s as EGLImage (%s)", fourcc_name(fb.fourcc).c_str(), egl_err().c_str());
    return img;
}

Gpu::Import* Gpu::import(const FbDesc& fb, std::string& err) {
    for (auto& imp : imports_) {
        if (imp->fb_id == fb.fb_id && imp->inode == fb.inode) {
            imp->last_used = draw_count_;
            return imp.get();
        }
    }

    EGLImage img = create_image(fb, err);
    if (img == EGL_NO_IMAGE) return nullptr;

    auto imp = std::make_unique<Import>();
    imp->fb_id = fb.fb_id;
    imp->inode = fb.inode;
    imp->image = img;
    imp->last_used = draw_count_;
    imp->keep.reset(fcntl(fb.fds[0].get(), F_DUPFD_CLOEXEC, 0));
    glGenTextures(1, &imp->tex);
    drain_gl_errors();

    bool ok = false;
    if (!fourcc_is_yuv(fb.fourcc)) {
        glBindTexture(GL_TEXTURE_2D, imp->tex);
        image_target_texture_(GL_TEXTURE_2D, img);
        ok = glGetError() == GL_NO_ERROR;
        if (ok) imp->target = GL_TEXTURE_2D;
    }
    // Some layouts can only be sampled as external images (and YUV always is).
    if (!ok && have_external_) {
        glDeleteTextures(1, &imp->tex);
        glGenTextures(1, &imp->tex);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, imp->tex);
        image_target_texture_(GL_TEXTURE_EXTERNAL_OES, img);
        ok = glGetError() == GL_NO_ERROR;
        if (ok) imp->target = GL_TEXTURE_EXTERNAL_OES;
    }
    if (!ok) {
        err = strfmt("cannot bind %s %s framebuffer as a texture", fourcc_name(fb.fourcc).c_str(),
                     modifier_name(fb.modifier).c_str());
        glDeleteTextures(1, &imp->tex);
        eglDestroyImage(display_, img);
        return nullptr;
    }
    glTexParameteri(imp->target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(imp->target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    LOG_D("imported fb %u (%ux%u %s %s, %d plane(s)) as %s", fb.fb_id, fb.width, fb.height,
          fourcc_name(fb.fourcc).c_str(), modifier_name(fb.modifier).c_str(), fb.planes,
          imp->target == GL_TEXTURE_2D ? "2D" : "external");
    imports_.push_back(std::move(imp));
    evict_imports();
    return imports_.back().get();
}

void Gpu::evict_imports() {
    // Compositors cycle through 2-4 buffers; drop anything not drawn for a while, and keep
    // the cache small.
    auto drop = [&](size_t i) {
        glDeleteTextures(1, &imports_[i]->tex);
        eglDestroyImage(display_, imports_[i]->image);
        imports_.erase(imports_.begin() + static_cast<std::ptrdiff_t>(i));
    };
    for (size_t i = 0; i < imports_.size();) {
        if (imports_[i]->last_used + 240 < draw_count_) drop(i);
        else ++i;
    }
    while (imports_.size() > 16) {
        size_t oldest = 0;
        for (size_t i = 1; i < imports_.size(); ++i)
            if (imports_[i]->last_used < imports_[oldest]->last_used) oldest = i;
        drop(oldest);
    }
}

bool Gpu::bind_fbo(GLuint tex, GLuint& fbo, std::string& err) {
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    const GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        err = strfmt("framebuffer incomplete (0x%x)", st);
        glDeleteFramebuffers(1, &fbo);
        fbo = 0;
        return false;
    }
    return true;
}

bool Gpu::create_dmabuf_target(uint32_t w, uint32_t h, bool allow_tiled, Target& t, std::string& err) {
    if (!gbm_) {
        err = "GBM is not available on this GPU";
        return false;
    }
    if (!make_current()) {
        err = "eglMakeCurrent failed";
        return false;
    }
    t = Target{};
    t.width = w;
    t.height = h;
    bool linear = !allow_tiled;
    if (linear && !linear_renderable()) {
        // NVIDIA: GBM refuses RENDERING|LINEAR and EGL lists LINEAR as external-only, so GL can
        // sample a linear buffer but never draw into one.
        err = "this GPU cannot render into linear buffers (its EGL lists LINEAR as sample-only); DMA-BUF output "
              "here needs a client that accepts tiled buffers (KMSCAP_START_ALLOW_TILED). CPU readers use SHM";
        return false;
    }
    for (int attempt = 0; attempt < 2 && !t.bo; ++attempt) {
        if (linear) {
            t.bo = gbm_bo_create(gbm_, w, h, GBM_FORMAT_XRGB8888, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
            if (!t.bo) {
                const uint64_t lin = DRM_FORMAT_MOD_LINEAR;
                t.bo = gbm_bo_create_with_modifiers2(gbm_, w, h, GBM_FORMAT_XRGB8888, &lin, 1, GBM_BO_USE_RENDERING);
            }
        } else {
            t.bo = gbm_bo_create(gbm_, w, h, GBM_FORMAT_XRGB8888, GBM_BO_USE_RENDERING);
            // One fd per buffer on the wire: layouts with auxiliary planes go linear instead.
            if (t.bo && gbm_bo_get_plane_count(t.bo) != 1) {
                gbm_bo_destroy(t.bo);
                t.bo = nullptr;
                linear = true;
            }
        }
    }
    if (!t.bo) {
        err = strfmt("cannot allocate a %ux%u %s XRGB8888 buffer: %s", w, h, linear ? "linear" : "tiled", std::strerror(errno));
        return false;
    }
    t.fd.reset(gbm_bo_get_fd(t.bo));
    t.stride = gbm_bo_get_stride(t.bo);
    t.offset = gbm_bo_get_offset(t.bo, 0);
    t.modifier = gbm_bo_get_modifier(t.bo);
    if (linear && t.modifier == DRM_FORMAT_MOD_INVALID) t.modifier = DRM_FORMAT_MOD_LINEAR;
    if (!t.fd.valid()) {
        err = "gbm_bo_get_fd failed";
        destroy_target(t);
        return false;
    }
    const off_t end = lseek(t.fd.get(), 0, SEEK_END);
    lseek(t.fd.get(), 0, SEEK_SET);
    t.size = end > 0 ? static_cast<uint64_t>(end) : static_cast<uint64_t>(t.offset) + static_cast<uint64_t>(t.stride) * h;

    int fd = t.fd.get();
    t.image = create_image(w, h, DRM_FORMAT_XRGB8888, t.modifier, 1, &fd, &t.offset, &t.stride, err);
    if (t.image == EGL_NO_IMAGE) {
        destroy_target(t);
        return false;
    }
    glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    drain_gl_errors();
    image_target_texture_(GL_TEXTURE_2D, t.image);
    if (glGetError() != GL_NO_ERROR || !bind_fbo(t.tex, t.fbo, err)) {
        if (err.empty()) err = "cannot render into the exported buffer";
        destroy_target(t);
        return false;
    }
    t.swap_rb = false;  // XRGB8888 image: GL red is the R byte already
    return true;
}

bool Gpu::create_texture_target(uint32_t w, uint32_t h, Target& t, std::string& err) {
    if (!make_current()) {
        err = "eglMakeCurrent failed";
        return false;
    }
    t = Target{};
    t.width = w;
    t.height = h;
    glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (!bind_fbo(t.tex, t.fbo, err)) {
        destroy_target(t);
        return false;
    }
    t.stride = w * 4;
    t.size = static_cast<uint64_t>(t.stride) * h;
    t.modifier = DRM_FORMAT_MOD_LINEAR;
    t.swap_rb = true;  // RGBA texture: write B,G,R,A so the bytes read back are B,G,R,X
    return true;
}

void Gpu::destroy_target(Target& t) {
    make_current();
    if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
    if (t.tex) glDeleteTextures(1, &t.tex);
    if (t.image != EGL_NO_IMAGE) eglDestroyImage(display_, t.image);
    if (t.bo) gbm_bo_destroy(t.bo);
    t.fd.reset();
    t.fbo = t.tex = 0;
    t.image = EGL_NO_IMAGE;
    t.bo = nullptr;
}

void Gpu::draw_quad(GLuint tex, GLenum target, const std::array<float, 9>& texm, int32_t dx, int32_t dy, uint32_t dw,
                    uint32_t dh, uint32_t out_w, uint32_t out_h, bool swap_rb, bool opaque, Blend blend, float alpha,
                    bool nearest) {
    const Program& p = target == GL_TEXTURE_2D ? prog_2d_ : prog_ext_;
    glUseProgram(p.prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(target, tex);
    const GLint filter = nearest ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, filter);

    // Destination in normalised device coordinates. Memory row 0 (the top of the picture)
    // is at y = -1 both for render targets and for imported DMA-BUFs, so no flip.
    const float x0 = -1.0f + 2.0f * static_cast<float>(dx) / static_cast<float>(out_w);
    const float x1 = -1.0f + 2.0f * static_cast<float>(dx + static_cast<int64_t>(dw)) / static_cast<float>(out_w);
    const float y0 = -1.0f + 2.0f * static_cast<float>(dy) / static_cast<float>(out_h);
    const float y1 = -1.0f + 2.0f * static_cast<float>(dy + static_cast<int64_t>(dh)) / static_cast<float>(out_h);
    glUniform4f(p.u_dst, x0, y0, x1, y1);
    glUniformMatrix3fv(p.u_tex, 1, GL_FALSE, texm.data());
    glUniform1i(p.u_sampler, 0);
    glUniform1f(p.u_swap, swap_rb ? 1.0f : 0.0f);
    glUniform1f(p.u_opaque, opaque ? 1.0f : 0.0f);
    glUniform1f(p.u_premul, blend == Blend::Premultiplied ? 1.0f : 0.0f);
    glUniform1f(p.u_alpha, alpha);

    if (opaque && alpha >= 1.0f) {
        glDisable(GL_BLEND);
    } else {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(blend == Blend::Premultiplied ? GL_ONE : GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                            GL_ONE_MINUS_SRC_ALPHA);
    }

    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

bool Gpu::draw(const Scanout& s, Target& t, bool draw_cursor, std::string& err) {
    if (!make_current()) {
        err = "eglMakeCurrent failed";
        return false;
    }
    ++draw_count_;
    drain_gl_errors();
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, static_cast<GLsizei>(t.width), static_cast<GLsizei>(t.height));
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    for (const auto& l : s.layers) {
        if (!l.fb || l.dst_w == 0 || l.dst_h == 0 || l.src_w <= 0 || l.src_h <= 0) continue;
        const FbDesc& fb = *l.fb;

        // Implicit sync: wait (briefly) for the compositor's rendering into this buffer.
        // POLLIN on a DMA-BUF completes when its write fences have signalled.
        pollfd pfd{fb.fds[0].get(), POLLIN, 0};
        poll(&pfd, 1, 50);

        Import* imp = import(fb, err);
        if (!imp) return false;
        if (imp->target == GL_TEXTURE_EXTERNAL_OES && !have_external_) continue;

        const auto texm = layer_tex_matrix(l.src_x, l.src_y, l.src_w, l.src_h, fb.width, fb.height, l.rotation);
        const bool swapped = (l.rotation & 0xa) != 0;  // ROTATE_90 | ROTATE_270
        const double sw = swapped ? l.src_h : l.src_w, sh = swapped ? l.src_w : l.src_h;
        const bool nearest = sw == l.dst_w && sh == l.dst_h && l.src_x == static_cast<int64_t>(l.src_x) &&
                             l.src_y == static_cast<int64_t>(l.src_y);
        const bool opaque = l.blend == Blend::Opaque || !fourcc_has_alpha(fb.fourcc);
        draw_quad(imp->tex, imp->target, texm, l.dst_x, l.dst_y, l.dst_w, l.dst_h, t.width, t.height, t.swap_rb, opaque,
                  l.blend, l.alpha, nearest);
    }

    const CursorImage& c = s.cursor;
    if (draw_cursor && c.visible && c.src_w && c.src_h && c.rgba.size() >= static_cast<size_t>(c.src_w) * c.src_h * 4) {
        if (!cursor_tex_) glGenTextures(1, &cursor_tex_);
        glBindTexture(GL_TEXTURE_2D, cursor_tex_);
        if (c.serial != cursor_serial_) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(c.src_w), static_cast<GLsizei>(c.src_h), 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, c.rgba.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            cursor_serial_ = c.serial;
        }
        const uint32_t dw = c.dst_w ? c.dst_w : c.src_w, dh = c.dst_h ? c.dst_h : c.src_h;
        const auto texm = layer_tex_matrix(0, 0, c.src_w, c.src_h, c.src_w, c.src_h, 1u);
        draw_quad(cursor_tex_, GL_TEXTURE_2D, texm, c.x, c.y, dw, dh, t.width, t.height, t.swap_rb, false,
                  Blend::Premultiplied, 1.0f, dw == c.src_w && dh == c.src_h);
    }

    glFinish();
    const GLenum e = glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (e != GL_NO_ERROR) {
        err = strfmt("GL error 0x%x while compositing", e);
        return false;
    }
    return true;
}

bool Gpu::read_pixels(Target& t, uint8_t* dst, std::string& err) {
    if (!make_current()) {
        err = "eglMakeCurrent failed";
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glReadPixels(0, 0, static_cast<GLsizei>(t.width), static_cast<GLsizei>(t.height), GL_RGBA, GL_UNSIGNED_BYTE, dst);
    const GLenum e = glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (e != GL_NO_ERROR) {
        err = strfmt("glReadPixels failed: GL error 0x%x", e);
        return false;
    }
    return true;
}

bool Gpu::create_source_buffer(uint32_t w, uint32_t h, uint32_t fourcc, SourceBuffer& b, std::string& err) {
    if (!gbm_) {
        err = "GBM is not available on this GPU";
        return false;
    }
    if (!make_current()) {
        err = "eglMakeCurrent failed";
        return false;
    }
    b = SourceBuffer{};
    // Prefer the driver's own (tiled / compressed) layouts, like a compositor's scanout.
    std::vector<uint64_t> mods;
    for (uint64_t m : modifiers_for(fourcc, false))
        if (m != DRM_FORMAT_MOD_LINEAR && m != DRM_FORMAT_MOD_INVALID) mods.push_back(m);
    if (!mods.empty())
        b.bo = gbm_bo_create_with_modifiers2(gbm_, w, h, fourcc, mods.data(), static_cast<unsigned>(mods.size()),
                                             GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT);
    if (!b.bo && !mods.empty())
        b.bo = gbm_bo_create_with_modifiers2(gbm_, w, h, fourcc, mods.data(), static_cast<unsigned>(mods.size()),
                                             GBM_BO_USE_RENDERING);
    if (!b.bo) b.bo = gbm_bo_create(gbm_, w, h, fourcc, GBM_BO_USE_RENDERING);
    if (!b.bo) {
        err = strfmt("cannot allocate a %ux%u %s source buffer", w, h, fourcc_name(fourcc).c_str());
        return false;
    }
    b.width = w;
    b.height = h;
    b.fourcc = fourcc;
    b.modifier = gbm_bo_get_modifier(b.bo);
    b.planes = gbm_bo_get_plane_count(b.bo);
    int fds[4] = {-1, -1, -1, -1};
    for (int i = 0; i < b.planes && i < 4; ++i) {
        b.fds[static_cast<size_t>(i)].reset(gbm_bo_get_fd_for_plane(b.bo, i));
        b.offsets[static_cast<size_t>(i)] = gbm_bo_get_offset(b.bo, i);
        b.pitches[static_cast<size_t>(i)] = gbm_bo_get_stride_for_plane(b.bo, i);
        fds[i] = b.fds[static_cast<size_t>(i)].get();
    }
    b.image = create_image(w, h, fourcc, b.modifier, b.planes, fds, b.offsets.data(), b.pitches.data(), err);
    if (b.image == EGL_NO_IMAGE) {
        destroy_source_buffer(b);
        return false;
    }
    glGenTextures(1, &b.tex);
    glBindTexture(GL_TEXTURE_2D, b.tex);
    drain_gl_errors();
    image_target_texture_(GL_TEXTURE_2D, b.image);
    if (glGetError() != GL_NO_ERROR || !bind_fbo(b.tex, b.fbo, err)) {
        if (err.empty()) err = "cannot render into the source buffer";
        destroy_source_buffer(b);
        return false;
    }
    return true;
}

void Gpu::destroy_source_buffer(SourceBuffer& b) {
    make_current();
    if (b.fbo) glDeleteFramebuffers(1, &b.fbo);
    if (b.tex) glDeleteTextures(1, &b.tex);
    if (b.image != EGL_NO_IMAGE) eglDestroyImage(display_, b.image);
    if (b.bo) gbm_bo_destroy(b.bo);
    for (auto& f : b.fds) f.reset();
    b.fbo = b.tex = 0;
    b.image = EGL_NO_IMAGE;
    b.bo = nullptr;
}

bool Gpu::fill_rects(SourceBuffer& b, const std::vector<Rect>& rects) {
    if (!make_current()) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, b.fbo);
    glViewport(0, 0, static_cast<GLsizei>(b.width), static_cast<GLsizei>(b.height));
    glEnable(GL_SCISSOR_TEST);
    for (const auto& r : rects) {
        // Window y = 0 is memory row 0, the top of the picture.
        glScissor(r.x, r.y, r.w, r.h);
        glClearColor(r.r / 255.0f, r.g / 255.0f, r.b / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glDisable(GL_SCISSOR_TEST);
    glFinish();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return glGetError() == GL_NO_ERROR;
}

}  // namespace kmscap
