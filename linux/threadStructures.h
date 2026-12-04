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
#include "crypto/crypto.hpp"

//=============================================================================
// GLOBALS
//=============================================================================

extern SwapBuffer<CaptureConfig> g_captureData;  // internal: capture thread settings
extern SwapBuffer<LinuxState>    g_linuxState;   // outgoing: Linux state sent to Windows
extern SwapBuffer<WinState>      g_winState;     // incoming: Windows state received from Windows

// Session keys generated during handshake — set by main after auth, read by capture + telem
extern crypto::SessionKeys g_sessionKeys;

void InitThreadStructures();
