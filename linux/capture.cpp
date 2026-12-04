#include "udp.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xfixes.h>
#include <sys/shm.h>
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

Display*        display = nullptr;
Window          window;
XShmSegmentInfo shminfo;
XImage*         ximage  = nullptr;

static inline void blendCursor(uint32_t* fb, int fbW, int fbH, XFixesCursorImage* cur) {
    int ox = cur->x - (int)cur->xhot;
    int oy = cur->y - (int)cur->yhot;
    int cw = (int)cur->width;
    int ch = (int)cur->height;

    for (int row = 0; row < ch; row++) {
        int fy = oy + row;
        if (fy < 0 || fy >= fbH) continue;
        uint32_t* dst_row = fb + fy * fbW;
        const unsigned long* src_row = cur->pixels + row * cw;
        for (int col = 0; col < cw; col++) {
            int fx = ox + col;
            if (fx < 0 || fx >= fbW) continue;
            uint32_t cpx = (uint32_t)src_row[col]; // ARGB
            uint8_t a = cpx >> 24;
            if (a == 0) continue;
            uint8_t* dst = (uint8_t*)&dst_row[fx];
            uint8_t inv = 255 - a;
            // XFixes: A[31:24] R[23:16] G[15:8] B[7:0]
            // framebuffer bytes (RGBX): byte0=R byte1=G byte2=B
            dst[0] = (uint8_t)(((uint16_t)((cpx >> 16) & 0xFF) * a + (uint16_t)dst[0] * inv) >> 8);
            dst[1] = (uint8_t)(((uint16_t)((cpx >>  8) & 0xFF) * a + (uint16_t)dst[1] * inv) >> 8);
            dst[2] = (uint8_t)(((uint16_t)( cpx        & 0xFF) * a + (uint16_t)dst[2] * inv) >> 8);
        }
    }
}

static bool InitShm(int width, int height) {
    if (!XShmQueryExtension(display)) {
        printf("Capture: XShm extension not available\n");
        return false;
    }

    ximage = XShmCreateImage(display,
                             DefaultVisual(display, DefaultScreen(display)),
                             DefaultDepth(display,  DefaultScreen(display)),
                             ZPixmap, nullptr, &shminfo, width, height);
    if (!ximage) {
        printf("Capture: XShmCreateImage failed\n");
        return false;
    }

    shminfo.shmid = shmget(IPC_PRIVATE,
                           ximage->bytes_per_line * ximage->height,
                           IPC_CREAT | 0777);
    if (shminfo.shmid < 0) {
        printf("Capture: shmget failed\n");
        return false;
    }

    shminfo.shmaddr  = ximage->data = (char*)shmat(shminfo.shmid, nullptr, 0);
    shminfo.readOnly = False;

    if (!XShmAttach(display, &shminfo)) {
        printf("Capture: XShmAttach failed\n");
        shmdt(shminfo.shmaddr);
        shmctl(shminfo.shmid, IPC_RMID, nullptr);
        return false;
    }

    shmctl(shminfo.shmid, IPC_RMID, nullptr);
    return true;
}

static void CleanupShm() {
    if (ximage) {
        XShmDetach(display, &shminfo);
        shmdt(shminfo.shmaddr);
        XDestroyImage(ximage);
        ximage = nullptr;
    }
    if (display) {
        XCloseDisplay(display);
        display = nullptr;
    }
}

static inline void publishState(ThreadState s, AppErr e) {
    g_linuxState.back()->captureState = s;
    g_linuxState.back()->error        = e;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();
}

void capture() {
    publishState(TS_RUNNING, AE_NONE);

    SetUdp(IntToIp(g_config->winIp), g_config->toWin.displayPort);

    display = XOpenDisplay(nullptr);
    if (!display) {
        publishState(TS_ERROR, AE_DISPLAY);
        printf("Capture: XOpenDisplay failed\n");
        return;
    }

    window = DefaultRootWindow(display);
    XWindowAttributes attrs;
    XGetWindowAttributes(display, window, &attrs);

    // Verify XFixes is available
    int xfixes_event_base_unused, xfixes_err;
    bool xfixes_ok = XFixesQueryExtension(display, &xfixes_event_base_unused, &xfixes_err);

    if (!InitShm(attrs.width, attrs.height)) {
        publishState(TS_ERROR, AE_SHM);
        XCloseDisplay(display);
        display = nullptr;
        return;
    }

    // Publish initial resolution
    g_linuxState.back()->captureWidth  = (uint16_t)attrs.width;
    g_linuxState.back()->captureHeight = (uint16_t)attrs.height;
    g_linuxState.back()->compQuality   = g_captureData.front()->compQuality;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();

    printf("Capture: running at %dx%d\n", attrs.width, attrs.height);

    auto frame_start = std::chrono::high_resolution_clock::now();

    // Capture loop — runs until Windows sends KCMD_STOP
    while (g_winState.front()->captureCmd != KCMD_STOP) {
        const CaptureConfig* cfg = g_captureData.front();

        if (!XShmGetImage(display, window, ximage, 0, 0, AllPlanes)) {
            // Transient capture error — mark and continue, don't exit
            g_linuxState.back()->error = AE_CAPTURE;
            g_linuxState.swap();
            *g_linuxState.back() = *g_linuxState.front();
            usleep(cfg->delay);
            continue;
        }

        if (xfixes_ok) {
            XFixesCursorImage* cur = XFixesGetCursorImage(display);
            if (cur) {
                blendCursor(reinterpret_cast<uint32_t*>(ximage->data), attrs.width, attrs.height, cur);
                XFree(cur);
            }
        }

        const unsigned char* data = reinterpret_cast<const unsigned char*>(ximage->data);
        CompressedFrame frame = compress_frame(data, attrs.width, attrs.height,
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
        // Only clear the error if we just had a transient one that recovered
        if (frame.data.empty() == false)
            g_linuxState.back()->error = AE_NONE;
        g_linuxState.swap();
        *g_linuxState.back() = *g_linuxState.front();

        usleep(cfg->delay);
    }

    publishState(TS_STOPPING, AE_NONE);
    udpClean();
    CleanupShm();
    publishState(TS_IDLE, AE_NONE);
    printf("Capture: stopped\n");
}
