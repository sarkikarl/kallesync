/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
 *
 * kmscap wire protocol, version 1.
 *
 * This header is MIT licensed on purpose: it is the only thing a client needs, and it
 * contains no code from the GPL server. See PROTOCOL.md for the full description.
 *
 * Transport: a Unix domain socket of type SOCK_SEQPACKET. One message per packet. Every
 * message starts with struct kmscap_header. All integers are in host byte order (client
 * and server are on the same machine). Messages that carry file descriptors attach them
 * with SCM_RIGHTS on that same packet.
 */
#ifndef KMSCAP_PROTOCOL_H
#define KMSCAP_PROTOCOL_H

#include <stdint.h>

#ifdef __cplusplus
#define KMSCAP_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
extern "C" {
#else
#define KMSCAP_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define KMSCAP_PROTOCOL_VERSION 1u
#define KMSCAP_MAGIC 0x5041434Bu /* "KCAP" in little-endian memory order */

/* Default socket file name. The server puts it in $XDG_RUNTIME_DIR, or in /run/kmscap
 * when it runs as root without one. */
#define KMSCAP_SOCKET_NAME "kmscap.sock"

#define KMSCAP_NAME_LEN 32
#define KMSCAP_DESC_LEN 64
#define KMSCAP_MAX_MONITORS 16
#define KMSCAP_MAX_BUFFERS 8
#define KMSCAP_MIN_BUFFERS 2
#define KMSCAP_DEFAULT_BUFFERS 4

/* DRM fourcc codes and modifiers used on the wire, so a client does not need drm_fourcc.h. */
#define KMSCAP_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
/* XRGB8888 is little-endian: bytes in memory are B, G, R, X. This is the only output format. */
#define KMSCAP_FOURCC_XRGB8888 KMSCAP_FOURCC('X', 'R', '2', '4')
#define KMSCAP_MOD_LINEAR 0ull
#define KMSCAP_MOD_INVALID 0x00ffffffffffffffull

enum kmscap_msg_type {
    /* client -> server */
    KMSCAP_MSG_HELLO = 1,
    KMSCAP_MSG_LIST_MONITORS = 2,
    KMSCAP_MSG_START = 3,
    KMSCAP_MSG_STOP = 4,
    KMSCAP_MSG_RELEASE = 5,

    /* server -> client */
    KMSCAP_MSG_HELLO_REPLY = 101,
    KMSCAP_MSG_MONITOR_LIST = 102,
    KMSCAP_MSG_STARTED = 103,
    KMSCAP_MSG_STOPPED = 104,
    KMSCAP_MSG_BUFFERS = 105, /* carries one fd per buffer */
    KMSCAP_MSG_FRAME = 106,
    KMSCAP_MSG_EVENT = 107,
    KMSCAP_MSG_ERROR = 108,
};

enum kmscap_transport {
    KMSCAP_TRANSPORT_AUTO = 0,   /* START only: DMA-BUF if the GPU can draw the layout asked for
                                    (linear unless ALLOW_TILED), else shared memory */
    KMSCAP_TRANSPORT_DMABUF = 1, /* fds are DMA-BUFs; bracket CPU reads with DMA_BUF_IOCTL_SYNC */
    KMSCAP_TRANSPORT_SHM = 2,    /* fds are sealed memfds */
};

/* kmscap_start.flags */
enum kmscap_start_flags {
    KMSCAP_START_NO_CURSOR = 1u << 0,   /* do not composite the hardware cursor */
    KMSCAP_START_EVERY_VBLANK = 1u << 1, /* send a frame every refresh, even if nothing changed */
    KMSCAP_START_ALLOW_TILED = 1u << 2, /* DMA-BUF only: let the driver pick a tiled layout
                                           (check modifier; import on BUFFERS.device; not
                                           CPU-readable). NVIDIA needs it for DMA-BUF output */
};

/* kmscap_monitor_info.flags */
enum kmscap_monitor_flags {
    KMSCAP_MONITOR_CONNECTED = 1u << 0,
    KMSCAP_MONITOR_ACTIVE = 1u << 1,     /* has a CRTC with a mode set: capturable */
    KMSCAP_MONITOR_HDR = 1u << 2,        /* HDR (PQ) signalling is on; colours will be off */
    KMSCAP_MONITOR_DEFAULT = 1u << 3,    /* what an empty monitor name in START picks */
};

/* kmscap_buffers.flags */
enum kmscap_buffers_flags {
    KMSCAP_BUFFERS_SOURCE_HDR = 1u << 0, /* source is HDR (PQ); values are not tone-mapped */
    KMSCAP_BUFFERS_CPU_PATH = 1u << 1,   /* server copies with the CPU (no usable EGL on this GPU) */
    KMSCAP_BUFFERS_SYNTHETIC = 1u << 2,  /* server runs with --test-pattern */
};

/* kmscap_frame.flags */
enum kmscap_frame_flags {
    KMSCAP_FRAME_CURSOR_VISIBLE = 1u << 0, /* cursor composited at cursor_x/cursor_y */
    KMSCAP_FRAME_TIMER_TIMING = 1u << 1,   /* no vblank events: timestamps come from a timer */
    KMSCAP_FRAME_REPEAT = 1u << 2,         /* EVERY_VBLANK mode: scanout state did not change */
};

enum kmscap_event_code {
    KMSCAP_EVENT_MONITOR_LOST = 1,      /* monitor off or unplugged: no frames until it is back */
    KMSCAP_EVENT_MONITOR_RESTORED = 2,  /* a BUFFERS message follows */
    KMSCAP_EVENT_FORMAT_CHANGED = 3,    /* resolution or source changed; a BUFFERS message follows */
    KMSCAP_EVENT_WARNING = 4,           /* informational text */
};

enum kmscap_error_code {
    KMSCAP_ERR_BAD_REQUEST = 1,
    KMSCAP_ERR_NO_MONITOR = 2,
    KMSCAP_ERR_PERMISSION = 3,           /* server lacks CAP_SYS_ADMIN or device access */
    KMSCAP_ERR_TRANSPORT_UNAVAILABLE = 4,
    KMSCAP_ERR_INTERNAL = 5,
    KMSCAP_ERR_VERSION = 6,
    KMSCAP_ERR_STATE = 7,                /* e.g. START while already streaming */
};

struct kmscap_header {
    uint32_t magic;   /* KMSCAP_MAGIC */
    uint16_t version; /* KMSCAP_PROTOCOL_VERSION */
    uint16_t type;    /* enum kmscap_msg_type */
    uint32_t size;    /* total message size in bytes, header included */
    uint32_t reserved;
};

/* ---- client -> server ------------------------------------------------------------------ */

struct kmscap_hello {
    struct kmscap_header h;
    uint32_t client_version;
    uint32_t reserved;
};

/* LIST_MONITORS and STOP are a bare struct kmscap_header. */

struct kmscap_start {
    struct kmscap_header h;
    char monitor[KMSCAP_NAME_LEN]; /* "HDMI-A-1", "card1:DP-2", or "" for the default */
    uint32_t transport;            /* enum kmscap_transport */
    uint32_t buffer_count;         /* 0 = KMSCAP_DEFAULT_BUFFERS, else MIN..MAX */
    uint32_t flags;                /* enum kmscap_start_flags */
    uint32_t max_fps;              /* 0 = every new frame; otherwise at most this many per second */
};

/* Give a buffer back. Every FRAME must be released exactly once; until then the server will
 * not write into that buffer again. */
struct kmscap_release {
    struct kmscap_header h;
    uint32_t generation;
    uint32_t buffer;
};

/* ---- server -> client ------------------------------------------------------------------ */

struct kmscap_hello_reply {
    struct kmscap_header h;
    uint32_t server_version;
    uint32_t reserved;
    char server_name[KMSCAP_NAME_LEN];
};

struct kmscap_monitor_info {
    char name[KMSCAP_NAME_LEN];        /* connector name, e.g. "HDMI-A-1" */
    char description[KMSCAP_DESC_LEN]; /* monitor name from EDID, if any */
    char card[KMSCAP_NAME_LEN];        /* "card1" */
    char driver[KMSCAP_NAME_LEN];      /* kernel driver, e.g. "nvidia-drm", "amdgpu", "i915" */
    uint32_t connector_id;
    uint32_t crtc_id;      /* 0 if not active */
    uint32_t width;        /* active mode, 0 if not active */
    uint32_t height;
    uint32_t refresh_mhz;  /* refresh rate in millihertz, e.g. 59951 */
    uint32_t flags;        /* enum kmscap_monitor_flags */
};

struct kmscap_monitor_list {
    struct kmscap_header h;
    uint32_t count;
    uint32_t reserved;
    struct kmscap_monitor_info monitors[KMSCAP_MAX_MONITORS];
};

struct kmscap_started {
    struct kmscap_header h;
    char monitor[KMSCAP_NAME_LEN]; /* the monitor actually picked */
    uint32_t transport;            /* DMABUF or SHM */
    uint32_t buffer_count;
};

/* A new set of buffers. Sent after STARTED and again whenever the size or monitor changes
 * (generation goes up). Buffers from older generations are no longer used by the server:
 * unmap and close them once any FRAME of that generation you still hold is done. */
struct kmscap_buffers {
    struct kmscap_header h;
    uint32_t generation;
    uint32_t transport;    /* DMABUF or SHM */
    uint32_t count;        /* number of fds attached, one per buffer, in buffer order */
    uint32_t width;
    uint32_t height;
    uint32_t fourcc;       /* always KMSCAP_FOURCC_XRGB8888 (bytes B,G,R,X) */
    uint64_t modifier;     /* KMSCAP_MOD_LINEAR unless ALLOW_TILED was asked for */
    uint32_t stride;       /* bytes per row; >= width*4 (DMA-BUF may be padded) */
    uint32_t offset;       /* byte offset of the first pixel in each fd */
    uint64_t size;         /* bytes to mmap per fd */
    uint32_t refresh_mhz;
    uint32_t source_fourcc;   /* what the monitor scans out (informational) */
    uint64_t source_modifier; /* its layout (informational) */
    char monitor[KMSCAP_NAME_LEN];
    uint32_t flags;        /* enum kmscap_buffers_flags */
    uint32_t reserved;
    uint64_t device;       /* st_rdev of the GPU render node that drew the frames (DMA-BUFs belong
                              to it; import tiled buffers on this device), 0 on the CPU path */
};

struct kmscap_frame {
    struct kmscap_header h;
    uint32_t generation;
    uint32_t buffer;
    uint64_t frame_seq;    /* 0, 1, 2, ... for this stream */
    uint64_t vblank_seq;   /* kernel vblank counter of the CRTC when this picture appeared */
    int64_t vblank_ns;     /* CLOCK_MONOTONIC time of that vblank: the frame's timestamp. A picture
                              that waited for a free buffer keeps the vblank it appeared at */
    int64_t ready_ns;      /* CLOCK_MONOTONIC time the pixels were complete in the buffer */
    uint32_t missed_vblanks; /* vblanks since the previous FRAME the server could not look at */
    uint32_t dropped_frames; /* pictures since the previous FRAME that were replaced on screen
                                before they could be delivered (client held every buffer, or a
                                capture error). Pictures skipped for max_fps are not counted */
    uint32_t flags;        /* enum kmscap_frame_flags */
    int32_t cursor_x;      /* top-left of the cursor image in frame pixels */
    int32_t cursor_y;
    uint32_t reserved;
};

struct kmscap_event {
    struct kmscap_header h;
    uint32_t code; /* enum kmscap_event_code */
    uint32_t reserved;
    char monitor[KMSCAP_NAME_LEN];
    char message[128];
};

struct kmscap_error {
    struct kmscap_header h;
    uint32_t code; /* enum kmscap_error_code */
    uint32_t reserved;
    char message[200];
};

/* Sizes are part of the protocol. */
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_header) == 16, "header size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_hello) == 24, "hello size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_start) == 64, "start size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_release) == 24, "release size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_hello_reply) == 56, "hello_reply size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_monitor_info) == 184, "monitor_info size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_monitor_list) == 24 + 16 * 184, "monitor_list size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_started) == 56, "started size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_buffers) == 128, "buffers size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_frame) == 80, "frame size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_event) == 184, "event size");
KMSCAP_STATIC_ASSERT(sizeof(struct kmscap_error) == 224, "error size");

static inline void kmscap_init_header(struct kmscap_header* h, uint16_t type, uint32_t size) {
    h->magic = KMSCAP_MAGIC;
    h->version = (uint16_t)KMSCAP_PROTOCOL_VERSION;
    h->type = type;
    h->size = size;
    h->reserved = 0;
}

#ifdef __cplusplus
}
#endif

#endif /* KMSCAP_PROTOCOL_H */
