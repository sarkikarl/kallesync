#pragma once
#include <atomic>
#include <cstdint>

template<typename T>
struct SwapBuffer {
    T buf[2];
    std::atomic<int> idx{ 0 };

    T*       back()        { return &buf[1 - idx.load()]; }
    void     swap()        { idx.store(1 - idx.load()); }
    const T* front() const { return &buf[idx.load()]; }
};

#include "protocol.h"

//=============================================================================
// GLOBALS
//=============================================================================

// KBM hooks write this, telemetry reads it
extern SwapBuffer<KbmData>    g_kbm;

// Per-thread state atomics — written by each owning thread, read by telemetry to assemble WinState
extern std::atomic<uint8_t>  g_kbmThreadState;      // ThreadState
extern std::atomic<uint8_t>  g_viewportThreadState;  // ThreadState
extern std::atomic<uint8_t>  g_winError;             // AppErr
extern std::atomic<uint32_t> g_lastFrameTimeUs;      // last frame render time (us)
extern std::atomic<uint32_t> g_droppedFrames;        // cumulative frame drops

// Incoming from Linux — telemetry writes on receive, other threads read
extern SwapBuffer<LinuxState> g_linuxState;

void InitThreadStructures();
