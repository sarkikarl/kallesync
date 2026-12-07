#include <pulse/simple.h>
#include <pulse/error.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <csignal>

constexpr uint32_t SAMPLE_RATE    = 48000;
constexpr uint32_t CHANNELS       = 2;
constexpr uint32_t FRAMES_PER_PKT = 240;
constexpr uint32_t PCM_CHUNK      = FRAMES_PER_PKT * CHANNELS * sizeof(int16_t); // 960 bytes

static const char* AUDIO_SOCK = "/var/lib/kallesync/audio.sock";   // = AUDIO_SOCK in ../audio.h

// kallesync sends SIGTERM when it stops (stopAudioBridge), and also if it dies (PR_SET_PDEATHSIG).
static volatile bool g_running = true;
static void sigHandler(int) { g_running = false; }

int main() {
    // stdout goes to kallesync's journal through a pipe: send each line right away.
    setvbuf(stdout, nullptr, _IOLBF, 0);
    signal(SIGINT,  sigHandler);
    signal(SIGTERM, sigHandler);

    // Connect to backend Unix socket — retry until backend creates it
    int sock = -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, AUDIO_SOCK, sizeof(addr.sun_path) - 1);

    while (g_running) {
        sock = socket(AF_UNIX, SOCK_STREAM, 0);
        if (connect(sock, (sockaddr*)&addr, sizeof(addr)) == 0) break;
        close(sock);
        sock = -1;
        usleep(200000); // 200ms retry
    }
    if (sock < 0) return 1;

    // Open PipeWire monitor — captures whatever is playing on the default output
    pa_sample_spec spec = {};
    spec.format   = PA_SAMPLE_S16LE;
    spec.rate     = SAMPLE_RATE;
    spec.channels = CHANNELS;

    pa_buffer_attr attr = {};
    attr.maxlength = (uint32_t)-1;
    attr.fragsize  = PCM_CHUNK;

    int pa_err = 0;
    pa_simple* pa = pa_simple_new(
        nullptr,
        "KalleSync",
        PA_STREAM_RECORD,
        "@DEFAULT_MONITOR@",
        "monitor",
        &spec,
        nullptr,
        &attr,
        &pa_err
    );

    if (!pa) {
        fprintf(stderr, "Audio bridge: pa_simple_new failed: %s\n", pa_strerror(pa_err));
        close(sock);
        return 1;
    }

    printf("Audio bridge: streaming PipeWire monitor → backend socket\n");

    int16_t buf[FRAMES_PER_PKT * CHANNELS];

    while (g_running) {
        if (pa_simple_read(pa, buf, PCM_CHUNK, &pa_err) < 0) {
            fprintf(stderr, "Audio bridge: pa_simple_read failed: %s\n", pa_strerror(pa_err));
            break;
        }

        const uint8_t* ptr = reinterpret_cast<const uint8_t*>(buf);
        ssize_t remaining = (ssize_t)PCM_CHUNK;
        while (remaining > 0) {
            ssize_t n = write(sock, ptr, (size_t)remaining);
            if (n <= 0) goto done;
            ptr += n;
            remaining -= n;
        }
    }

done:
    pa_simple_free(pa);
    close(sock);
    printf("Audio bridge: stopped\n");
    return 0;
}
