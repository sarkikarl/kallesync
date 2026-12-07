#include "Telemetry.h"
#include "config.h"
#include "threadStructures.h"
#include "udpClient.h"
#include "udpServer.h"
#include "kbm.h"
#include <cstring>
#include <cstdio>
#include <chrono>
#include <thread>
#include <winsock2.h>

static const char* tsName(uint8_t s) {
    switch (s) {
        case TS_IDLE:     return "IDLE";
        case TS_RUNNING:  return "RUN";
        case TS_ERROR:    return "ERR";
        case TS_STOPPING: return "STOP";
        default:          return "?";
    }
}

static const char* aeName(uint8_t e) {
    switch (e) {
        case AE_NONE:     return "NONE";
        case AE_DISPLAY:  return "DISPLAY";
        case AE_SHM:      return "SHM";
        case AE_CAPTURE:  return "CAPTURE";
        case AE_COMPRESS: return "COMPRESS";
        case AE_SEND:     return "SEND";
        case AE_SOCKET:   return "SOCKET";
        case AE_VIEWPORT: return "VIEWPORT";
        case AE_KBM_HOOK: return "KBM_HOOK";
        default:          return "?";
    }
}

void Telemain() {
    udpServer server = udpServerStart("any", g_config->kbmRecvPort, 1024);
    udpClient client = udpClientStart(g_config->linuxIP, g_config->kbmSendPort);

    // Non-blocking: the send rate must never depend on Linux's replies. A blocking recv here
    // turns every lost or missing reply into a stall in mouse updates.
    u_long nonBlocking = 1;
    ioctlsocket(server.in, FIONBIO, &nonBlocking);

    ToLinux  outgoing;
    FromLinux incoming;
    int debugTick = 0;

    // Per-direction counters
    // Windows→Linux: stream_id=1, Linux→Windows: stream_id=0
    uint64_t telemSendCounter = 0;
    uint64_t telemRecvNext = 0;   // lowest counter still accepted from Linux: replays are dropped

    // Only the Linux machine's packets count
    in_addr linuxAddr = {};
    inet_pton(AF_INET, g_config->linuxIP, &linuxAddr);

    // Encrypted send buffer (stack — ToLinux is small)
    uint8_t enc_out[sizeof(ToLinux) + crypto::OVERHEAD];
    // Decrypted receive buffer
    uint8_t dec_in[sizeof(FromLinux)];

    while (true) {
        // --- Assemble outgoing WinState from atomics ---
        WinState ws;
        ws.kbmState      = g_kbmThreadState.load();
        ws.viewportState = g_viewportThreadState.load();
        ws.captureCmd    = KCMD_START;
        ws.error         = g_winError.load();
        ws.frameTimeUs   = g_lastFrameTimeUs.load();
        ws.droppedFrames = g_droppedFrames.load();

        memcpy(&outgoing.kbm, g_kbm.front(), sizeof(KbmData));
        outgoing.kbm.wheelDelta = TakeWheelDelta();  // each notch goes out exactly once
        outgoing.winState = ws;

        // --- Encrypt and send ToLinux (stream_id=1 = Windows→Linux) ---
        size_t enc_len = crypto::encrypt_packet(
            g_config->sessionKeys.telemKey,
            telemSendCounter++, 1,
            reinterpret_cast<const uint8_t*>(&outgoing), sizeof(outgoing),
            enc_out);
        udpSend(reinterpret_cast<const char*>(enc_out), enc_len, client);

        // --- Receive and decrypt FromLinux (stream_id=0 = Linux→Windows) ---
        // Drain whatever arrived since last tick; returns false at once when empty.
        while (udpServerGet(server)) {
            const uint8_t* pkt = reinterpret_cast<const uint8_t*>(server.buf);
            const size_t len = (size_t)server.bytesReceived;
            uint64_t counter = 0;
            uint32_t stream = 0;
            // Not from Linux, the wrong size, forged, old or repeated: dropped silently
            if (server.client.sin_addr.s_addr != linuxAddr.s_addr ||
                len != sizeof(FromLinux) + crypto::OVERHEAD ||
                !crypto::packet_nonce(pkt, len, counter, stream) ||
                stream != 0 || counter < telemRecvNext ||
                crypto::decrypt_packet(g_config->sessionKeys.telemKey, pkt, len, dec_in) != sizeof(FromLinux))
                continue;
            telemRecvNext = counter + 1;

            memcpy(&incoming, dec_in, sizeof(FromLinux));
            *g_linuxState.back() = incoming.linuxState;
            g_linuxState.swap();
            *g_linuxState.back() = *g_linuxState.front();
        }

        if (++debugTick >= 70) {
            debugTick = 0;
            const LinuxState& ls = *g_linuxState.front();

            printf("[WIN] kbm:%s vp:%s err:%s | frameTime:%uus dropped:%u\n",
                   tsName(ws.kbmState), tsName(ws.viewportState), aeName(ws.error),
                   ws.frameTimeUs, ws.droppedFrames);

            printf("[LIN] cap:%s main:%s aud:%s err:%s | capTime:%uus res:%ux%u q:%u\n",
                   tsName(ls.captureState), tsName(ls.mainState), tsName(ls.audioState), aeName(ls.error),
                   ls.captureFrameUs, ls.captureWidth, ls.captureHeight, ls.compQuality);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(14));
    }
}
