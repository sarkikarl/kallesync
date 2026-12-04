#include "threadStructures.h"
#include "config.h"
#include <cstring>

SwapBuffer<CaptureConfig> g_captureData;
SwapBuffer<LinuxState>    g_linuxState;
SwapBuffer<WinState>      g_winState;
crypto::SessionKeys       g_sessionKeys;

void InitThreadStructures() {
    // Capture config defaults
    memset(&g_captureData.buf[0], 0, sizeof(CaptureConfig));
    g_captureData.buf[0].compQuality = 95;
    g_captureData.buf[0].delay       = 5000;  // 5ms between frames
    g_captureData.buf[1] = g_captureData.buf[0];

    // Linux state: all threads start idle
    memset(&g_linuxState.buf[0], 0, sizeof(LinuxState));
    g_linuxState.buf[0].captureState = TS_IDLE;
    g_linuxState.buf[0].mainState    = TS_IDLE;
    g_linuxState.buf[0].audioState   = TS_IDLE;
    g_linuxState.buf[0].error        = AE_NONE;
    g_linuxState.buf[0].compQuality  = g_captureData.buf[0].compQuality;
    g_linuxState.buf[1] = g_linuxState.buf[0];

    // Win state: default until first packet arrives
    memset(&g_winState.buf[0], 0, sizeof(WinState));
    g_winState.buf[0].kbmState      = TS_IDLE;
    g_winState.buf[0].viewportState = TS_IDLE;
    g_winState.buf[0].captureCmd    = KCMD_NONE;
    g_winState.buf[0].error         = AE_NONE;
    g_winState.buf[1] = g_winState.buf[0];

    // Session keys zeroed until handshake completes
    memset(&g_sessionKeys, 0, sizeof(g_sessionKeys));
}
