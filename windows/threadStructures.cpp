#include "threadStructures.h"
#include <cstring>

SwapBuffer<KbmData>    g_kbm;
SwapBuffer<LinuxState> g_linuxState;

std::atomic<uint8_t>  g_kbmThreadState     { TS_IDLE };
std::atomic<uint8_t>  g_viewportThreadState{ TS_IDLE };
std::atomic<uint8_t>  g_winError           { AE_NONE };
std::atomic<uint32_t> g_lastFrameTimeUs    { 0 };
std::atomic<uint32_t> g_droppedFrames      { 0 };

void InitThreadStructures() {
    memset(&g_kbm.buf[0], 0, sizeof(KbmData));
    memset(&g_kbm.buf[1], 0, sizeof(KbmData));

    memset(&g_linuxState.buf[0], 0, sizeof(LinuxState));
    g_linuxState.buf[0].captureState = TS_IDLE;
    g_linuxState.buf[0].mainState    = TS_IDLE;
    g_linuxState.buf[0].audioState   = TS_IDLE;
    g_linuxState.buf[0].error        = AE_NONE;
    g_linuxState.buf[1] = g_linuxState.buf[0];
}
