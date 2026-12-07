#include "udp.h"
#include <unistd.h>
#include <cstdio>
#include <iostream>
#include "frameComp.h"
#include <chrono>
#include <thread>
#include "capture.h"
#include <cstring>
#include "threadStructures.h"
#include "config.h"
#include "protocol.h"
#include "main.h"
#include "kmscapture/kmscapture.h"

// Screen capture through the kmscap server (linux/kmscapture). kmscap reads the monitor
// straight from KMS/DRM and draws the cursor into each frame.

static inline void publishState(ThreadState s, AppErr e) {
    g_linuxState.back()->captureState = s;
    g_linuxState.back()->error        = e;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();
}

kmscapture::Options captureOptions() {
    kmscapture::Options opts;
    opts.socket = "/run/kmscap/kmscap.sock";  // kmscap runs as root (kmscap.service)
    // opts.monitor stays empty: kmscap's default, the first active monitor on a real GPU
    // (BMC VGA outputs such as mgag200 come last)
    opts.every_vblank = true;  // a fresh picture every refresh, as when the screen was grabbed
                               // every loop; also catches Xorg drawing without page flips
    return opts;
}

void capture() {
    publishState(TS_RUNNING, AE_NONE);

    SetUdp(IntToIp(g_config->winIp), g_config->toWin.displayPort);

    // Connect to kmscap and start the stream. The error codes are the ones Windows already
    // knows: AE_DISPLAY = kmscap not reachable or it refused, AE_SHM = kmscap's frame
    // buffers unusable.
    kmscapture::StreamInfo info;
    kmscapture::Status started = kmscapture::start(captureOptions(), &info);
    if (started != kmscapture::Status::Ok) {
        publishState(TS_ERROR, started == kmscapture::Status::NoBuffers ? AE_SHM : AE_DISPLAY);
        printf("Capture: kmscap start failed: %s\n", kmscapture::last_error().c_str());
        return;
    }

    // Publish initial resolution
    g_linuxState.back()->captureWidth  = (uint16_t)info.width;
    g_linuxState.back()->captureHeight = (uint16_t)info.height;
    g_linuxState.back()->compQuality   = g_captureData.front()->compQuality;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();

    printf("Capture: running at %dx%d\n", info.width, info.height);

    auto frame_start = std::chrono::high_resolution_clock::now();

    // Capture loop — runs until Windows sends KCMD_STOP or the program stops
    while (g_running.load() && g_winState.front()->captureCmd != KCMD_STOP) {
        const CaptureConfig* cfg = g_captureData.front();

        // Newest picture; waits for the next one if none is queued (every_vblank: one per
        // refresh), so this paces the loop instead of a fixed sleep. Cursor already drawn in.
        kmscapture::Frame shot;
        kmscapture::Status got = kmscapture::get_frame(shot, 100);
        if (got == kmscapture::Status::NoFrame) {
            // No picture yet (stream just started, or the monitor is off): nothing to send
            usleep(cfg->delay);
            continue;
        }
        if (got != kmscapture::Status::Ok) {
            // Transient capture error — mark and continue, don't exit
            g_linuxState.back()->error = AE_CAPTURE;
            g_linuxState.swap();
            *g_linuxState.back() = *g_linuxState.front();
            usleep(cfg->delay);
            continue;
        }

        // Bytes B,G,R,X with rows of width*4: what compress_frame and the Windows viewer expect
        CompressedFrame frame = compress_frame(shot.data, shot.width, shot.height,
                                               TJPF_RGBX, cfg->compQuality);

        if (frame.data.empty()) {
            g_linuxState.back()->error = AE_COMPRESS;
            g_linuxState.swap();
            *g_linuxState.back() = *g_linuxState.front();
        } else {
            sendFrame(frame);
        }

        // Measure and publish frame time
        auto frame_end = std::chrono::high_resolution_clock::now();
        uint32_t frameUs = (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
                               frame_end - frame_start).count();
        frame_start = frame_end;

        g_linuxState.back()->captureFrameUs = frameUs;
        g_linuxState.back()->compQuality    = cfg->compQuality;
        // kmscap follows resolution changes, so the size can change mid-stream
        g_linuxState.back()->captureWidth   = (uint16_t)shot.width;
        g_linuxState.back()->captureHeight  = (uint16_t)shot.height;
        // Only clear the error if we just had a transient one that recovered
        if (frame.data.empty() == false)
            g_linuxState.back()->error = AE_NONE;
        g_linuxState.swap();
        *g_linuxState.back() = *g_linuxState.front();
    }

    publishState(TS_STOPPING, AE_NONE);
    udpClean();
    kmscapture::stop();
    publishState(TS_IDLE, AE_NONE);
    printf("Capture: stopped\n");
}
