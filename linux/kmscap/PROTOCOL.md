# kmscap protocol, version 1

This document describes how a client talks to the kmscap server. Everything a client needs is in two MIT-licensed headers:
- [protocol/kmscap_protocol.h](protocol/kmscap_protocol.h): message structs and constants.
- [protocol/kmscap_ipc.h](protocol/kmscap_ipc.h): `kmscap_send` and `kmscap_recv`, which send and receive one message with its file descriptors.

A client includes those headers and nothing else from this folder, so it can use any license. [client/kmscap_client.cpp](client/kmscap_client.cpp) is a complete client.

## Connection

- **Socket:** a Unix domain socket of type `SOCK_SEQPACKET` at `$XDG_RUNTIME_DIR/kmscap.sock`. When the server runs as root, it is at `/run/kmscap/kmscap.sock`. The server can be pointed elsewhere with `--socket`.
- **Who may connect:** the server's own user, root, and any UID given with `--allow-uid`. The server checks this with `SO_PEERCRED` and closes other connections at once.
- **Framing:** one message per packet. Every message starts with `struct kmscap_header`: magic `KMSCAP_MAGIC`, version, type, total size in bytes and a reserved field. Integers are in host byte order, because both ends are on the same machine.
- **Sizes:** each message has a fixed size, checked by static asserts in the header. A message of the wrong size is rejected.
- **File descriptors:** they travel with `SCM_RIGHTS` on the packet of the message that carries them. Only BUFFERS carries fds. `kmscap_recv` sets `MSG_CMSG_CLOEXEC` on them.
- **Several clients:** each connection is independent and can capture any monitor, including the same one as another client.
- **Slow readers:** the server does not wait more than 2 seconds for a client that stops reading its socket. After that it closes the connection.

## Session

```
client                                   server
HELLO                         ------>
                              <------    HELLO_REPLY
LIST_MONITORS (optional)      ------>
                              <------    MONITOR_LIST
START                         ------>
                              <------    STARTED
                              <------    BUFFERS (fds)            generation 1
                              <------    FRAME (buffer 0)
RELEASE (gen 1, buffer 0)     ------>
                              <------    FRAME (buffer 1)
                                  ...
                              <------    EVENT FORMAT_CHANGED     e.g. resolution change
                              <------    BUFFERS (fds)            generation 2
                              <------    FRAME (gen 2, ...)
                                  ...
STOP                          ------>
                              <------    STOPPED
```

1. **HELLO first.** LIST_MONITORS and START are refused with `ERROR BAD_REQUEST` until HELLO has been answered. A packet that is not a kmscap message (wrong magic) gets `ERROR BAD_REQUEST`, and the server closes the connection.
2. **One stream per connection.** START while a stream is running gets `ERROR STATE`. After STOP, START can be sent again, for example to switch monitor or transport.
3. **Closing the socket** stops the stream. The server then drops its references to the buffers.

## Messages

### Client to server

| Type | Struct | Meaning |
|---|---|---|
| `HELLO` (1) | `kmscap_hello` | `client_version` = `KMSCAP_PROTOCOL_VERSION`. |
| `LIST_MONITORS` (2) | `kmscap_header` | Ask for MONITOR_LIST. |
| `START` (3) | `kmscap_start` | Start capturing. See the fields below. |
| `STOP` (4) | `kmscap_header` | Stop. Answered with STOPPED. |
| `RELEASE` (5) | `kmscap_release` | Give a buffer back: `generation` and `buffer` from the FRAME. |

`kmscap_start` fields:
- **`monitor`:** which monitor to capture. See [Monitor names](#monitor-names). An empty name means the default.
- **`transport`:** one of the following.
  - `AUTO`: DMA-BUF if the GPU can draw the layout asked for, else shared memory.
  - `DMABUF`: DMA-BUF only. Fails if the GPU can't provide it.
  - `SHM`: shared memory only.
- **`buffer_count`:** from 2 to 8. 0 means 4.
- **`flags`:**
  - `NO_CURSOR`: do not composite the hardware cursor.
  - `EVERY_VBLANK`: send a frame every refresh, even if nothing changed.
  - `ALLOW_TILED`: DMA-BUF may use a tiled layout; see [Reading pixels](#reading-pixels).
- **`max_fps`:** 0 means no limit. Otherwise the server sends at most that many frames per second. Pictures skipped this way are not counted as dropped.

### Server to client

| Type | Struct | Meaning |
|---|---|---|
| `HELLO_REPLY` (101) | `kmscap_hello_reply` | `server_version` and a name such as `"kmscap 0.1.0"`. |
| `MONITOR_LIST` (102) | `kmscap_monitor_list` | Up to 16 `kmscap_monitor_info` entries. |
| `STARTED` (103) | `kmscap_started` | The monitor actually picked, the transport chosen and the buffer count. |
| `STOPPED` (104) | `kmscap_header` | The stream is gone: reply to STOP, or after an unrecoverable error. |
| `BUFFERS` (105) | `kmscap_buffers` + fds | A new set of buffers, called a generation. |
| `FRAME` (106) | `kmscap_frame` | A buffer now holds a new frame. |
| `EVENT` (107) | `kmscap_event` | Something happened to the monitor. |
| `ERROR` (108) | `kmscap_error` | A request failed, or the stream failed. |

Each `kmscap_monitor_info` holds:
- **Identity:** the connector name (`HDMI-A-1`), the EDID description (`S240HL`), the card (`card2`) and the kernel driver (`nvidia-drm`).
- **IDs:** the connector ID, and the CRTC ID (0 if the monitor is not active).
- **Mode:** the active width and height, and the refresh rate in millihertz.
- **Flags:**
  - `CONNECTED`
  - `ACTIVE`: has a mode set, so it can be captured.
  - `HDR`: HDR signalling is on.
  - `DEFAULT`: what an empty monitor name picks.

## Buffers

A **BUFFERS** message describes all buffers of one generation and attaches one fd per buffer, in buffer order.

Its fields:
- **`generation`:** goes up every time the buffers are replaced. FRAME and RELEASE refer to a buffer by `(generation, buffer)`.
- **`transport`:** `DMABUF` or `SHM`. AUTO is never sent here.
- **`width`, `height`:** the frame size, which is the monitor's mode size.
- **`fourcc`:** always `KMSCAP_FOURCC_XRGB8888`, so the bytes in memory are B, G, R, X. That is KalleSync's network layout: `compress_frame(..., TJPF_RGBX)` takes it as is.
- **`modifier`:** `KMSCAP_MOD_LINEAR`, unless `ALLOW_TILED` was asked for and the driver picked a tiled layout.
- **`stride`, `offset`, `size`:**
  - `stride`: bytes per row, at least `width*4`. DMA-BUFs may be padded.
  - `offset`: where the first pixel is.
  - `size`: how many bytes to `mmap`.
- **`refresh_mhz`:** the monitor's refresh rate.
- **`source_fourcc`, `source_modifier`:** what the monitor scans out, for information.
- **`monitor`:** the connector name.
- **`device`:** `st_rdev` of the GPU render node that drew the frames, or 0 on the CPU path. A GPU importer must use this device.
- **`flags`:**
  - `SOURCE_HDR`: the source is HDR (PQ) and not tone-mapped.
  - `CPU_PATH`: the server composites on the CPU.
  - `SYNTHETIC`: the server runs `--test-pattern`.

**When BUFFERS is sent:**
- After STARTED, unless the monitor is off. In that case EVENT MONITOR_LOST comes instead.
- After EVENT FORMAT_CHANGED: a resolution change, or a re-setup after hotplug.
- After EVENT MONITOR_RESTORED.

Each generation is announced exactly once.

**Ownership:**
- A FRAME gives the client `(generation, buffer)`. The server does not write into that buffer again until the client sends RELEASE for it.
- Release every FRAME exactly once, as soon as you have copied the pixels out or your GPU has finished reading them.
- When a new generation arrives, the old buffers are never written again. Finish any old FRAME you are still holding, then unmap and close the old fds.
- RELEASE for an old generation is ignored, so sending one does no harm.

**If the client holds every buffer** when a new picture appears, the server keeps the picture pending:
- If a buffer comes back before the screen changes again, the picture is sent late. It keeps the timestamp of the vblank at which it appeared.
- If the screen changes first, the picture is lost and counted in `dropped_frames`.

Pictures are never silently lost, and never sent twice.

## Reading pixels

**SHM.** The fds are sealed memfds whose size can't change, so a mapping can never fault.
- `mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0)`.
- Row `y` starts at `offset + y*stride`.

**DMA-BUF, linear** (`modifier == KMSCAP_MOD_LINEAR`). There are two ways to use it:
- **CPU:** map it like SHM. Bracket every read with `DMA_BUF_IOCTL_SYNC`: `DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ` before, and `DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ` after. If `mmap` fails, restart with `SHM`.
- **GPU:** import it with `EGL_EXT_image_dma_buf_import`, Vulkan `VK_EXT_external_memory_dma_buf`, or VA-API.

Reading a DMA-BUF that lives in video memory through `mmap` can be slow, so CPU readers on discrete GPUs may prefer `SHM`. `kmscap-client` prints the copy time, so you can compare the two.

**DMA-BUF, tiled** (any other modifier, only with `ALLOW_TILED`):
- Import it on the GPU given by `device`, with that modifier, stride and offset. For example, use `EGL_LINUX_DMA_BUF_EXT` with `EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT` and `EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT`.
- The CPU cannot read a tiled buffer.
- On NVIDIA this is the only DMA-BUF output. The driver can sample linear buffers but not render into them, so there:
  - `DMABUF` without `ALLOW_TILED` fails with `TRANSPORT_UNAVAILABLE`.
  - `AUTO` without `ALLOW_TILED` gives `SHM`.

The server finishes the frame before sending FRAME: it calls `glFinish`, or completes the copy. No fence needs to be waited on.

## Frames

`kmscap_frame` fields:

| Field | Meaning |
|---|---|
| `generation`, `buffer` | Which buffer holds the frame. |
| `frame_seq` | 0, 1, 2, ... for this stream. A gap would mean a lost message, which does not happen on a local seqpacket socket. |
| `vblank_seq` | The CRTC's vblank counter when this picture appeared on screen. It increases strictly from frame to frame. |
| `vblank_ns` | `CLOCK_MONOTONIC` time of that vblank. This is the frame's timestamp. |
| `ready_ns` | `CLOCK_MONOTONIC` time the pixels were complete in the buffer. |
| `missed_vblanks` | Vblanks since the previous FRAME that the server never looked at, because it was busy or woke late. |
| `dropped_frames` | Pictures since the previous FRAME that were replaced on screen before they could be delivered. Causes: the client held every buffer, or capture failed. |
| `flags` | `CURSOR_VISIBLE` (cursor composited at `cursor_x`, `cursor_y`), `TIMER_TIMING` and `REPEAT`; see below. |
| `cursor_x`, `cursor_y` | Top-left of the cursor image, in frame pixels. |

`vblank_ns` comes from the kernel's vblank event, which is the moment the picture started scanning out. Latency (`now - vblank_ns`) is therefore measured from when the picture was really on screen.

Flags:
- **`TIMER_TIMING`:** the driver gives no vblank events (some simple display drivers), so frames are paced by a timer at the refresh rate. Timestamps are then that timer's ticks.
- **`REPEAT`:** only with `EVERY_VBLANK`. Nothing changed since the previous FRAME.

**When a frame is sent.** Every vblank, the server compares the state of each plane on the CRTC with the previous vblank. That state is the framebuffer, position, size, rotation, alpha and blend mode, plus the cursor's position and image. A FRAME is sent when something changed. With `EVERY_VBLANK`, a frame is sent at every vblank.

A compositor that draws into the same framebuffer without flipping produces no change in plane state. Such updates are only seen with `EVERY_VBLANK`. This mostly means X11 without page flips.

**Accounting.** Every vblank between two frames is a missed vblank, a vblank without a new picture, a dropped picture, or a picture that went out in a frame. The test pattern changes at every vblank, so for it this identity must hold exactly:

```
last.vblank_seq - first.vblank_seq ==
    (frames - 1) + sum(dropped_frames) + sum(missed_vblanks)   (sums over frames after the first)
```

`kmscap-client --verify-test-pattern` checks it.

## Events and errors

`kmscap_event` carries `code`, the monitor's name and a message.

| Event | Meaning | What follows |
|---|---|---|
| `MONITOR_LOST` (1) | The monitor was switched off (no mode) or unplugged. No frames until it is back. The server retries every second and on every hotplug. | MONITOR_RESTORED |
| `MONITOR_RESTORED` (2) | The monitor is back. | BUFFERS (new generation) |
| `FORMAT_CHANGED` (3) | Resolution changed, or a hotplug somewhere made the server set up again. That can happen even if this monitor did not change. | BUFFERS (new generation) |
| `WARNING` (4) | Information only. Example: "monitor is in HDR (PQ) mode: values are passed through, not tone-mapped". | Nothing |

The server stays on the monitor it picked at START, even when that monitor is gone. It does not switch to another one.

`kmscap_error` carries `code` and a message.

| Error | Typical cause |
|---|---|
| `BAD_REQUEST` (1) | Malformed message, wrong size, out-of-range START fields, or a request before HELLO. |
| `NO_MONITOR` (2) | No active monitor matches the name. |
| `PERMISSION` (3) | The server lacks CAP_SYS_ADMIN or device access. The message says what to do. |
| `TRANSPORT_UNAVAILABLE` (4) | The transport asked for is not possible here. Example: `DMABUF` without `ALLOW_TILED` on NVIDIA. |
| `INTERNAL` (5) | Anything else. The message has details. |
| `VERSION` (6) | `header.version` is not 1. The server closes the connection. |
| `STATE` (7) | START while a stream is running. |

An ERROR in reply to START means no stream was created. An ERROR during a stream, followed by STOPPED, means the stream ended. A client can send START again.

## Monitor names

START's `monitor` field accepts these forms:
- `""`: the default monitor, the first active one on a GPU with a render node. MONITOR_LIST marks it `DEFAULT`.
- `HDMI-A-1`, `DP-2`, `eDP-1`, `VGA-1`: the kernel's connector name.
- `card2:HDMI-A-1`: the same, on a given card, when several cards have the same connector name.
- `HDMI-1`, `DisplayPort-1` and similar: Sunshine-style aliases. The type can be any common spelling, followed by the kernel's index, which starts at 1.
- `S240HL`: the monitor's EDID name, if it is unique.
- `0`, `1`, ...: an index into MONITOR_LIST.

## Test pattern

`kmscap --test-pattern cpu|gpu` serves a synthetic monitor, `TEST-1`, instead of real ones. It needs no privileges. Every frame is fully defined, so a client can check pixels exactly. For a frame of width `W` and height `H`, and frame number `n`:

**Rows `0 .. 3H/4 - 1`:** 8 vertical bars, each `W/8` wide. From left to right:

| Bar | R, G, B |
|---|---|
| white | 255, 255, 255 |
| yellow | 255, 255, 0 |
| cyan | 0, 255, 255 |
| green | 0, 255, 0 |
| magenta | 255, 0, 255 |
| red | 255, 0, 0 |
| blue | 0, 0, 255 |
| black | 0, 0, 0 |

**Rows `3H/4 .. H - 1`:** grey (64, 64, 64), with a white box that moves 8 pixels per frame. The box is `max(8, W/16)` wide and `max(4, H/8)` tall.

**Cursor (unless `NO_CURSOR`):**
- A 32×32 image.
- The inner 24×24 is opaque orange (255, 128, 0).
- The ring around it is 50% grey. It is premultiplied, so the stored value is (128, 128, 128) with alpha 128.
- The cursor's top-left is at `x = W/2 + round(sin(n * 0.03) * 0.4 * W)`, `y = 7H/8 - 16`.
- `FRAME.cursor_x` and `FRAME.cursor_y` report this position.

**Other options:**
- `--test-format` sets the source format: XR24, XB24, AR24 or XR30. The output is always XRGB8888, so this tests the conversion.
- `--test-resize S` switches between the full size and 3/4 size every S seconds. This tests generations.
- In `gpu` mode the source is a tiled GPU buffer when the driver offers a tiled modifier, which tests the import path.
- The pattern changes at every vblank, which is what makes the accounting identity above exact.

## Compatibility

`header.version` must equal `KMSCAP_PROTOCOL_VERSION`, which is 1. A server that gets another version answers `ERROR VERSION` and closes the connection. Fields named `reserved` must be zero.
