#include "udp.h"
#include "threadStructures.h"
#include <atomic>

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

// Frame counter — incremented once per sendFrame call
static std::atomic<uint64_t> s_frameCounter{0};

void sendFrame(CompressedFrame frame) {
    const size_t jpeg_len = frame.data.size();

    // Encrypt entire JPEG frame once into a temporary buffer
    // Layout: [nonce:12][ciphertext:jpeg_len][tag:16]
    const size_t enc_len = jpeg_len + crypto::OVERHEAD;
    std::vector<uint8_t> enc_buf(enc_len);

    crypto::encrypt_packet(
        g_sessionKeys.captureKey,
        s_frameCounter.fetch_add(1), 0,   // stream_id=0 = capture
        frame.data.data(), jpeg_len,
        enc_buf.data());

    // Chunk the encrypted blob — same chunking protocol as before
    const uint8_t* ptr = enc_buf.data();
    size_t remaining   = enc_len;

    uint32_t total_chunks = (uint32_t)((enc_len + 1399) / 1400);  // ceil(enc_len / 1400)
    uint32_t chunk_index  = 0;

    static uint32_t iteration = 0;
    if (iteration > 256) iteration = 0;
    uint32_t current_iteration = iteration++;

    while (remaining > 0) {
        size_t chunk_size = std::min(size_t(1400), remaining);

        unsigned char send_buffer[1400 + 13];
        send_buffer[0] = 0;  // type 0 = chunk
        memcpy(send_buffer + 1,  &current_iteration, 4);
        memcpy(send_buffer + 5,  &chunk_index,       4);
        memcpy(send_buffer + 9,  &total_chunks,      4);
        memcpy(send_buffer + 13, ptr, chunk_size);

        sendto(out, send_buffer, 13 + chunk_size, 0, (sockaddr*)&server, sizeof(server));

        ptr       += chunk_size;
        remaining -= chunk_size;
        chunk_index++;
    }

    // Metadata packet — carries width/height/format for this frame
    unsigned char metaData[17];
    metaData[0] = 1;  // type 1 = metadata
    memcpy(metaData + 1,  &current_iteration, 4);
    memcpy(metaData + 5,  &frame.width,       4);
    memcpy(metaData + 9,  &frame.height,      4);
    memcpy(metaData + 13, &frame.pixel_format, 4);
    sendto(out, metaData, 17, 0, (sockaddr*)&server, sizeof(server));
}

int udpClean() {
    closesocket(out);
    winsockCleanup();
    return 0;
}
