#pragma once
// Wire protocol shared by linux/ and windows/. Both sides build this one file, so a
// struct change reaches both at once; the static_asserts below catch size changes.
#include <cstdint>
#include <cstdio>
#include <string>

// IP helpers
inline uint32_t ipToInt(const std::string& ip) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
#ifdef _WIN32
    sscanf_s(ip.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d);
#else
    sscanf(ip.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d);
#endif
    return (a << 24) | (b << 16) | (c << 8) | d;
}
inline std::string IntToIp(uint32_t ip) {
    return std::to_string((ip >> 24) & 0xFF) + "." +
           std::to_string((ip >> 16) & 0xFF) + "." +
           std::to_string((ip >>  8) & 0xFF) + "." +
           std::to_string( ip        & 0xFF);
}

//=============================================================================
// ENUMS — shared meaning on both machines, same values each side
//=============================================================================

enum ThreadState : uint8_t {
    TS_IDLE     = 0,
    TS_RUNNING  = 1,
    TS_ERROR    = 2,
    TS_STOPPING = 3,
};

enum CtrlCmd : uint8_t {
    KCMD_NONE    = 0,
    KCMD_START   = 1,
    KCMD_STOP    = 2,
    KCMD_RESTART = 3,
};

enum AppErr : uint8_t {
    AE_NONE      = 0,
    // AE_DISPLAY: kmscap not reachable or it refused. AE_SHM: kmscap's frame buffers unusable.
    // (The names are older than kmscap. Keep the values: Windows decodes them.)
    AE_DISPLAY   = 1,
    AE_SHM       = 2,
    AE_CAPTURE   = 3,
    AE_COMPRESS  = 4,
    AE_SEND      = 5,
    AE_SOCKET    = 6,
    AE_VIEWPORT  = 7,
    AE_KBM_HOOK  = 8,
};

#pragma pack(push, 1)

struct KbmData {
    int32_t mouseX, mouseY;
    int16_t wheelDelta;
    bool    keys[140];
    bool    buttons[5];
};

struct WinState {
    uint8_t  kbmState;
    uint8_t  viewportState;
    uint8_t  captureCmd;
    uint8_t  error;
    uint32_t frameTimeUs;
    uint32_t droppedFrames;
};

struct LinuxState {
    uint8_t  captureState;
    uint8_t  mainState;
    uint8_t  audioState;
    uint8_t  error;
    uint32_t captureFrameUs;
    uint16_t captureWidth;
    uint16_t captureHeight;
    uint16_t compQuality;
    uint16_t _pad;
};

struct ToLinux {
    KbmData  kbm;
    WinState winState;
};

struct FromLinux {
    LinuxState linuxState;
};

// Linux-internal only — not sent over wire
struct CaptureConfig {
    uint16_t compQuality;
    uint16_t width;
    uint16_t height;
    uint16_t delay;
};

// Used by SetSettings.h — not sent over wire
struct AudioInfo {
    int16_t  channels;
    int16_t  bits_per_sample;
    uint16_t sample_rate;
};

// Login credentials: sent by Windows after handshake (encrypted with telemKey)
struct LoginRequest {
    char username[64];
    char password[128];
};

// Login result: sent by Linux after PAM + session setup (encrypted with telemKey)
struct LoginResponse {
    uint8_t success;    // 1 = session active and ready, 0 = failed
    uint8_t error_code; // LoginError
};

#pragma pack(pop)

// Sizes on the wire. If one of these fails, the struct changed: update both sides
// together and change the number here on purpose.
static_assert(sizeof(KbmData)       == 155, "KbmData wire size changed");
static_assert(sizeof(WinState)      == 12,  "WinState wire size changed");
static_assert(sizeof(LinuxState)    == 16,  "LinuxState wire size changed");
static_assert(sizeof(ToLinux)       == 167, "ToLinux wire size changed");
static_assert(sizeof(FromLinux)     == 16,  "FromLinux wire size changed");
static_assert(sizeof(LoginRequest)  == 192, "LoginRequest wire size changed");
static_assert(sizeof(LoginResponse) == 2,   "LoginResponse wire size changed");

enum LoginError : uint8_t {
    LE_NONE         = 0,
    LE_BAD_CREDS    = 1,   // PAM refused the Linux username or password
    LE_SESSION_FAIL = 2,   // no desktop session could be started, or the backend is stopping
    LE_TIMEOUT      = 3,   // the desktop session didn't come up within 60 s
    LE_NO_SCREEN    = 4,   // kmscap gave no screen size for 5 minutes; the backend exits
};
