# kmscap

kmscap is a video-only screen capture server for Linux. It reads what each monitor is actually showing straight from KMS/DRM. Compositor, X11 and Wayland don't matter, and there is no portal dialog. It composites the hardware cursor into the frame, timestamps every frame with its vblank, and serves the frames to local programs over a Unix domain socket. Frames are passed as DMA-BUF file descriptors (zero-copy) or as shared memory.

It handles no keyboard, mouse or other input, and opens no input devices.

| Folder | What | License |
|---|---|---|
| `src/` | the `kmscap` server | GPL-3.0-only, partly derived from Sunshine; see [NOTICE.md](NOTICE.md) |
| `protocol/` | the socket protocol: two C headers, all a client needs | MIT |
| `client/` | `kmscap-client`, a test client | MIT |
| `tests/`, `tools/` | unit tests, end-to-end test, license check | GPL (unit tests), MIT (scripts) |

The protocol is described in [PROTOCOL.md](PROTOCOL.md).

## Packages

To build (Ubuntu/Debian):

```sh
sudo apt install build-essential cmake pkg-config \
    libdrm-dev libgbm-dev libegl-dev libgles-dev libcap-dev \
    libturbojpeg0-dev libgtest-dev libcap2-bin
```

- `libturbojpeg0-dev` is only needed for `kmscap-client`.
- `libgtest-dev` is only needed for the unit tests.
- `libcap2-bin` provides `setcap`.

To run, the server needs `libdrm2 libgbm1 libegl1 libgles2 libcap2` plus the GPU's EGL driver:
- **AMD, Intel:** Mesa (`libegl-mesa0 libgbm1`).
- **NVIDIA:** the proprietary driver, version 495 or newer for GBM, with kernel modesetting on. Check `cat /sys/module/nvidia_drm/parameters/modeset`; it must print `Y`. If it doesn't, add `nvidia-drm.modeset=1` to the kernel command line.

The client needs `libturbojpeg`.

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure     # optional; needs no privileges
sudo cmake --install build                     # /usr/local/bin/kmscap and kmscap-client
```

Options:
- `-DKMSCAP_BUILD_CLIENT=OFF`: build without the client.
- `-DKMSCAP_BUILD_TESTS=OFF`: build without the tests.

The client can also be built on its own from `client/`. It never sees the server's sources.

## Permissions

**1. CAP_SYS_ADMIN on the binary.** The kernel gives framebuffer handles (`drmModeGetFB2`) only to the DRM master, which is the compositor, or to a process with CAP_SYS_ADMIN. Sunshine's KMS capture needs the same. Grant it as a file capability:

```sh
sudo setcap cap_sys_admin+p /usr/local/bin/kmscap
getcap /usr/local/bin/kmscap        # cap_sys_admin=p
```

How kmscap uses the capability:
- It keeps CAP_SYS_ADMIN in the permitted set only, drops every other capability, clears the ambient set and sets `no_new_privs`.
- It raises the capability only around the calls that need it: opening the card, `drmModeGetFB2` and exporting the buffers.
- It never holds DRM master. If opening a card made it master because nobody else was, it drops master at once.

Points to watch:
- **Rebuilding or reinstalling the binary removes the capability.** Run `setcap` again afterwards.
- **File capabilities are ignored** on filesystems mounted `nosuid` and on some network filesystems. Install to a local disk, for example with `cmake --install`.
- **Anyone who can run this binary can read every screen on the machine.** Limit who can execute it:

  ```sh
  sudo chown root:"$(id -gn)" /usr/local/bin/kmscap
  sudo chmod 0750 /usr/local/bin/kmscap
  sudo setcap cap_sys_admin+p /usr/local/bin/kmscap   # chown clears it; set it again
  ```

**2. Access to `/dev/dri/card*` and `/dev/dri/renderD*`.** On a desktop session logind grants this to the logged-in user. Over SSH, as a service, or on a headless machine, add the user to the `video` and `render` groups, then log in again:

```sh
sudo usermod -aG video,render "$USER"
```

**3. Who may connect.** The socket is `$XDG_RUNTIME_DIR/kmscap.sock`, with mode 0600. Only the same user and root may connect, which is checked with `SO_PEERCRED`. To let another user connect, run `kmscap --allow-uid UID`; the socket is then mode 0666 and the UID check still applies.

**Not needed:** root, DRM master, D-Bus, a portal or PipeWire, and input devices.

`kmscap --check` reports what is missing for each monitor:

```
CAP_SYS_ADMIN permitted: NO
  -> frames cannot be read. Run: sudo setcap cap_sys_admin+p /usr/local/bin/kmscap
...
card2:HDMI-A-1 (nvidia-drm):
  capture: FAILED: the kernel returns no framebuffer handles: kmscap needs CAP_SYS_ADMIN ...
```

## Running

```sh
kmscap --list                 # monitors on every card
kmscap --check                # permissions and GPU support, per monitor
kmscap                        # serve $XDG_RUNTIME_DIR/kmscap.sock until Ctrl-C
```

From another terminal:

```sh
kmscap-client --list
kmscap-client --seconds 5 --out-dir /tmp/shots          # default monitor
kmscap-client --monitor card2:HDMI-A-1 --transport shm
```

The client asks for frames and copies each one out the way KalleSync does. It then encodes the frame with KalleSync's own `compress_frame()`: JPEG 4:2:0, quality 95, from bytes B,G,R,X treated as `TJPF_RGBX`. It prints one line per frame and then a summary. This sample is from the GPU test pattern on an RTX 3070:

```
monitor     TEST-1, 1920x1080 @ 60.000 Hz
source      XR24, modifier 0x0300000000606014
transport   shared memory, 4 buffers, XR24 (bytes B,G,R,X), stride 7680
gpu         renderD129 (226:129)
frames      60 in 0.98 s = 60.00 fps (from vblank timestamps); 0 repeats, 0 missed vblanks, 0 dropped by the server
latency     vblank -> client: avg 3.70, p50 3.34, p95 5.23, max 9.97 ms
            of which capture (vblank -> pixels ready): avg 3.67, p95 5.20 ms; socket: avg 0.028 ms
client      copy-out avg 1.93 ms, JPEG encode avg 10.22 ms (p95 10.69)
network     KalleSync payload: CompressedFrame{width=1920 height=1080 pixel_format=2 (TJPF_RGBX)}, JPEG 4:2:0 q=95, avg 42.4 KB = 33 UDP packets/frame (1400-byte chunks + metadata)
```

It writes three files:
- `frame_network.jpg`: the exact network payload. Red and blue look swapped in a normal viewer.
- `frame_viewer.jpg`: decoded the way the Windows viewer does it, so colours look right.
- `frame_lossless.ppm`: the raw pixels.

kmscap only sends a frame when the screen changes. On an idle desktop, move the mouse, or pass `--every-vblank`.

## How it works

**Monitors.** Every connector on every `/dev/dri/card*` is listed with its CRTC, mode, EDID name and HDR state. The default monitor is the first active one on a GPU with a render node. Monitors can be picked by connector name (`HDMI-A-1`), `card:connector`, EDID name, list index or Sunshine-style alias (`HDMI-1`).

**Pacing.**
- kmscap waits for each vblank of the monitor's CRTC with a DRM vblank event.
- At each vblank it reads the state of every plane on that CRTC: framebuffer, source and destination rectangles, rotation, alpha and blend mode. It also reads the cursor.
- If nothing changed, nothing is sent. If something changed, the frame is composited and sent, stamped with the kernel's time for that vblank.
- Vblanks that kmscap could not look at are reported as `missed_vblanks`.
- Drivers without vblank events, such as some BMC display chips, are paced by a timer instead, and their frames carry the `TIMER_TIMING` flag.

**Capture and compositing.** For each plane, kmscap does the following:
1. Turns the framebuffer into DMA-BUF fds (`drmModeGetFB2` and `drmPrimeHandleToFD`).
2. Imports them into EGL with their DRM format modifier. This covers tiled and compressed layouts: NVIDIA block-linear, AMD and Intel tiling and compression, and any other layout the driver can import.
3. Draws all planes in z-order into its own XRGB8888 buffer with OpenGL ES, with scaling, rotation, plane alpha and blending.

The cursor plane is read separately, the way Sunshine does it, and drawn on top. Before reading a framebuffer, kmscap waits for the compositor's rendering into it to finish (implicit sync). YUV planes, such as video overlays, are converted with the colour space and range the plane reports.

**Output.**
- **DMA-BUF transport:** the frame is drawn straight into a GBM buffer that the client receives as a DMA-BUF. That is one GPU pass from the screen to the client's buffer, and no CPU copy.
- **Shared-memory transport:** the GPU draws, and the frame is read back once into a sealed memfd.
- **No dropped or duplicated frames:**
  - A client holds a buffer from FRAME until RELEASE, and kmscap never writes into a held buffer.
  - If a client holds every buffer, the picture waits and goes out late, still with the timestamp of the vblank at which it appeared.
  - Only if the screen changes again before a buffer is free is the picture lost, and then it is counted in `dropped_frames`.
  - No picture is ever sent twice. The tests check this accounting exactly; see [PROTOCOL.md](PROTOCOL.md#frames).

**Changes.**
- **Resolution changes:** kmscap starts a new generation of buffers. The client gets a FORMAT_CHANGED event and a BUFFERS message.
- **Monitor switched off or unplugged:** the client gets MONITOR_LOST. kmscap keeps watching for that monitor, and when it is back the client gets MONITOR_RESTORED and new buffers.
- **Hotplug:** kmscap learns of it from kernel uevents.

**CPU path.** Display chips without a render node, such as `mgag200` on servers, are handled by the CPU. This works only for linear framebuffers in 8888, 2101010 and RGB565 formats.

## GPU notes

**NVIDIA:**
- Framebuffers are block-linear and are imported through EGL with their modifier. CUDA is not used.
- The NVIDIA EGL driver can sample linear buffers but cannot render into them; it lists LINEAR as external-only. So kmscap cannot produce a linear DMA-BUF there:
  - `AUTO` uses shared memory. This is the right choice for CPU consumers like KalleSync anyway, because it costs one fast DMA readback.
  - A GPU consumer can still get zero-copy DMA-BUFs by setting `ALLOW_TILED`. It must then import them with the modifier from BUFFERS.

**AMD and Intel (Mesa):** linear DMA-BUF output works. On a discrete GPU the buffer may live in video memory, where reading it through `mmap` is slow. Compare `--transport dmabuf` with `--transport shm` using the client's `copy-out` time.

## Tests

`ctest --test-dir build` runs these tests. None of them needs privileges.

- **Unit tests:** pixel conversion, cursor blending, texture matrices for all rotations, monitor naming and selection, protocol framing with fds, and CPU compositing.
- **GPU output tests:**
  - The test pattern is drawn into a tiled DMA-BUF and imported again the way a GPU client would; it must match a direct readback pixel for pixel.
  - The linear DMA-BUF is read by the CPU. This test is skipped on NVIDIA, where linear output is not possible.
- **End-to-end tests:** `kmscap --test-pattern cpu|gpu` serves a synthetic monitor. `kmscap-client --verify-test-pattern` receives it over every transport and checks the following:
  - Every colour bar and the cursor, both in the raw frame and after KalleSync's network JPEG.
  - Resolution changes.
  - With a deliberately slow client, that every vblank came back as a frame or as a dropped or missed count.
- **License check:** fails if the client includes any GPL header or contains any server symbol.

## Limitations

- **HDR:** an HDR (PQ) desktop is passed through without tone mapping, so colours look washed out. The server flags it in BUFFERS and sends a WARNING event.
- **Colour pipeline:** CRTC gamma, degamma and colour matrices are not applied. That includes Night Light and colour calibration. Frames have the colours of the framebuffers, not of the display's output.
- **No page flips:** a compositor that draws into the scanout buffer without page flips, as some X11 setups do, causes no plane change. Use `--every-vblank`, or `EVERY_VBLANK` in START.
- **Async flips:** with tearing (async) page flips, several flips can happen between two vblanks. Only the last one is seen.
- **Rotation:** plane rotation and reflection are unit-tested but have not been tested on hardware.

## Tested on

- **NVIDIA:**
  - GeForce RTX 3070 and Tesla V100, driver 580.196.07, with the GPU test pattern: tiled source import, cursor, colours, SHM output and tiled DMA-BUF output.
  - Real KMS capture on NVIDIA has not been tested yet.
- **Matrox G200 (`mgag200`) VGA, real KMS capture:** CPU path, timer pacing, 59.96 fps, 0 dropped frames.
- **AMD and Intel:** not tested yet.

## License

The server is GPL-3.0-only; see [LICENSE](LICENSE). Parts of it are derived from Sunshine; see [NOTICE.md](NOTICE.md) for the credits. The protocol headers and the test client are MIT; see [protocol/LICENSE](protocol/LICENSE) and [client/LICENSE](client/LICENSE). A client only has to speak the protocol to use kmscap, so it does not become GPL.
