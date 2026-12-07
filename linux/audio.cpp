#include "audio.h"
#include "threadStructures.h"
#include "config.h"
#include "protocol.h"
#include "udpClient.h"
#include "memoryServer.h"
#include "main.h"

#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>

constexpr uint32_t CHANNELS       = 2;
constexpr uint32_t FRAMES_PER_PKT = 240;
constexpr uint32_t PCM_CHUNK      = FRAMES_PER_PKT * CHANNELS * sizeof(int16_t); // 960 bytes

// Until the program stops or Windows sends KCMD_STOP
static bool keepRunning() {
    return g_running.load() && g_winState.front()->captureCmd != KCMD_STOP;
}

static inline void publishAudioState(ThreadState s, AppErr e) {
    g_linuxState.back()->audioState = s;
    g_linuxState.back()->error      = e;
    g_linuxState.swap();
    *g_linuxState.back() = *g_linuxState.front();
}

void audioCapture() {
    publishAudioState(TS_RUNNING, AE_NONE);

    int server_fd = create_server(AUDIO_SOCK);
    if (server_fd < 0) {
        printf("Audio: failed to create Unix socket\n");
        publishAudioState(TS_ERROR, AE_SOCKET);
        return;
    }

    // Timeout on accept() so we can check the stop condition
    struct timeval tv = { 1, 0 };
    setsockopt(server_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    udpClient netClient = udpClientStart(IntToIp(g_config->winIp).c_str(),
                                         g_config->toWin.audioPort);

    printf("Audio: waiting for userside bridge on %s\n", AUDIO_SOCK);

    uint8_t  pcmBuf[PCM_CHUNK];
    uint8_t  encBuf[PCM_CHUNK + crypto::OVERHEAD];
    // static: the count goes on when this thread is started again (Windows can stop and
    // restart capture). Starting over at 0 would repeat nonces under the same audio key, and
    // the viewer refuses packets older than the newest it played.
    static uint64_t sendCounter = 0;

    while (keepRunning()) {
        int client_fd = wait_for_client(server_fd);
        if (client_fd < 0) continue; // timeout — loop and re-check stop

        printf("Audio: bridge connected — encrypting and sending to port %u\n",
               g_config->toWin.audioPort);

        while (keepRunning()) {
            // Read exactly one PCM chunk from userside
            ssize_t total = 0;
            while (total < (ssize_t)PCM_CHUNK) {
                ssize_t n = read(client_fd, pcmBuf + total, PCM_CHUNK - (size_t)total);
                if (n <= 0) goto client_disconnected;
                total += n;
            }

            size_t enc_len = crypto::encrypt_packet(
                g_sessionKeys.AudioKey,
                sendCounter++, 2,
                pcmBuf, PCM_CHUNK,
                encBuf);

            udpSend(reinterpret_cast<const char*>(encBuf), enc_len, netClient);
        }

    client_disconnected:
        close(client_fd);
        printf("Audio: bridge disconnected\n");
    }

    publishAudioState(TS_STOPPING, AE_NONE);
    udpClientCleanup(netClient);
    close(server_fd);
    unlink(AUDIO_SOCK);
    publishAudioState(TS_IDLE, AE_NONE);
    printf("Audio: stopped\n");
}
