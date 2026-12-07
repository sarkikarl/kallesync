#include "udp.h"
#include "threadStructures.h"
#include "frame.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

using namespace std;

#ifdef _WIN32
WSADATA data;
WORD version;
int wsOK;
#endif

bool winsockStart() {
#ifdef _WIN32
    WSADATA data;
    WORD version = MAKEWORD(2, 2);
    int wsOK = WSAStartup(version, &data);
    if (wsOK != 0) {
        cout << "Cant start winsock " << wsOK << "\n";
        return false;
    }
#endif
    return true;
}

void winsockCleanup() {
#ifdef _WIN32
    WSACleanup();
#endif
}

sockaddr_in server;
SOCKET out;

int SetUdp(string ip, int port) {
    if (!winsockStart()) return 1;

    server.sin_family = AF_INET;
    server.sin_port = htons(port);
    inet_pton(AF_INET, ip.c_str(), &server.sin_addr);

    out = socket(AF_INET, SOCK_DGRAM, 0);
    if (out == INVALID_SOCKET) {
        cout << "Socket creation failed, errno " << WSAGetLastError() << endl;
        winsockCleanup();
        return 2;
    }
    return 0;
}

// Frame counter — incremented once per sendFrame call. Never reset while the program runs,
// so a nonce never repeats under the capture key, also when capture is restarted.
static std::atomic<uint64_t> s_frameCounter{0};

// Wire format in shared/frame.h. The viewer reads the frame's size from the JPEG, inside the
// encryption: there is no metadata packet any more.
void sendFrame(const CompressedFrame& frame) {
    const size_t jpeg_len = frame.data.size();

    // Encrypt entire JPEG frame once into a temporary buffer
    // Layout: [nonce:12][ciphertext:jpeg_len][tag:16]
    const size_t enc_len = jpeg_len + crypto::OVERHEAD;
    if (enc_len > frame::MAX_BYTES) {   // the viewer would drop it
        static bool told = false;
        if (!told) printf("Capture: dropping frames over %zu MiB (this one: %zu bytes)\n",
                          frame::MAX_BYTES >> 20, enc_len);
        told = true;
        return;
    }
    std::vector<uint8_t> enc_buf(enc_len);

    crypto::encrypt_packet(
        g_sessionKeys.captureKey,
        s_frameCounter.fetch_add(1), 0,   // stream_id=0 = capture
        frame.data.data(), jpeg_len,
        enc_buf.data());

    // Chunk the encrypted blob
    const uint8_t* ptr = enc_buf.data();
    size_t remaining   = enc_len;

    uint32_t total_chunks = (uint32_t)((enc_len + frame::CHUNK_DATA - 1) / frame::CHUNK_DATA);
    uint32_t chunk_index  = 0;

    static uint32_t number = 0;   // frame number, 0..frame::NUMBERS-1
    const uint32_t current_number = number;
    number = (number + 1) % frame::NUMBERS;

    while (remaining > 0) {
        size_t chunk_size = std::min(frame::CHUNK_DATA, remaining);

        unsigned char send_buffer[frame::CHUNK_MAX];
        frame::write_header(send_buffer, current_number, chunk_index, total_chunks);
        memcpy(send_buffer + frame::CHUNK_HEADER, ptr, chunk_size);

        sendto(out, send_buffer, frame::CHUNK_HEADER + chunk_size, 0, (sockaddr*)&server, sizeof(server));

        ptr       += chunk_size;
        remaining -= chunk_size;
        chunk_index++;
    }
}

int udpClean() {
    closesocket(out);
    winsockCleanup();
    return 0;
}
