#include "config.h"
#include "threadStructures.h"
#include "frame.h"
#include <iostream>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <vector>
#include <thread>
#include <mutex>
#include <string>
#include <chrono>
#include <turbojpeg.h>
#include <cstdint>
#include "viewport.h"
#include <cstring>
#include <random>
#include <fstream>

static HANDLE g_iocp = NULL;
static SOCKET g_sock = INVALID_SOCKET;

void renderFrame(const std::vector<uint8_t>& rawFrame, int width, int height);

// Frames put back together from their chunks (shared/frame.h). Only the packet consumer
// thread uses these.
static frame::Assembler g_assembler;
static uint64_t g_frameNext = 0;   // lowest frame counter still shown: older frames, and
                                   // repeats of frames already shown, are dropped

std::chrono::high_resolution_clock::time_point g_last_call;
bool g_first_call = true;

// Decrypts an assembled frame into JPEG bytes. Empty if it fails to authenticate (forged, or
// spoiled by a forged chunk), isn't a capture frame, or is older than a frame already shown.
static std::vector<uint8_t> decryptFrame(const std::vector<uint8_t>& packet) {
    uint64_t counter = 0;
    uint32_t stream = 0;
    if (packet.size() <= crypto::OVERHEAD ||
        !crypto::packet_nonce(packet.data(), packet.size(), counter, stream) ||
        stream != 0 || counter < g_frameNext)
        return {};
    std::vector<uint8_t> plain(packet.size() - crypto::OVERHEAD);
    if (crypto::decrypt_packet(g_config->sessionKeys.captureKey, packet.data(), packet.size(),
                               plain.data()) != plain.size())
        return {};
    g_frameNext = counter + 1;   // only an authentic frame moves the limit
    return plain;
}

// JPEG -> BGRX pixels. The size comes from the JPEG, which was authenticated with the rest
// of the frame.
std::vector<uint8_t> decompress_frame(const std::vector<uint8_t>& jpeg_data, int& width, int& height) {
    auto now = std::chrono::high_resolution_clock::now();
    if (!g_first_call) {
        long long us = std::chrono::duration_cast<std::chrono::microseconds>(
                           now - g_last_call).count();
        g_lastFrameTimeUs.store((uint32_t)us);
    } else {
        g_first_call = false;
    }
    g_last_call = now;

    std::vector<unsigned char> raw_data;
    static tjhandle decompressor = tjInitDecompress();   // the consumer thread's, kept
    if (!decompressor) return raw_data;

    int subsamp = 0, colorspace = 0;
    if (tjDecompressHeader3(decompressor, jpeg_data.data(), (unsigned long)jpeg_data.size(),
                            &width, &height, &subsamp, &colorspace) != 0 ||
        width <= 0 || height <= 0 || width > frame::MAX_SIDE || height > frame::MAX_SIDE)
        return raw_data;

    raw_data.resize((size_t)width * (size_t)height * tjPixelSize[TJPF_BGRX]);
    int ret = tjDecompress2(decompressor,
        jpeg_data.data(),
        (unsigned long)jpeg_data.size(),
        raw_data.data(),
        width, 0, height,
        TJPF_BGRX, TJFLAG_FASTDCT);

    if (ret != 0) raw_data.clear();
    return raw_data;
}

#include "packet_pipeline.h"

using namespace PacketPipeline;

RingBuffer<8192> packet_ring;
IOCPAdapter iocp_adapter(&packet_ring);

int framecount = 0;

// One received datagram, in the consumer thread. A frame is drawn once its last chunk is in.
void process_packet(const Packet& p) {
    if (!g_assembler.add(reinterpret_cast<const uint8_t*>(p.data.data()), p.size, p.timestamp))
        return;
    const std::vector<uint8_t> jpeg = decryptFrame(g_assembler.frame());
    if (jpeg.empty()) return;
    int width = 0, height = 0;
    const std::vector<uint8_t> pixels = decompress_frame(jpeg, width, height);
    if (!pixels.empty()) renderFrame(pixels, width, height);
}

void ConsumePackets(int max_packets) {
    Packet p;
    int processed = 0;
    while (processed < max_packets && packet_ring.try_pop(p)) {
        process_packet(p);
        processed++;
    }
}

using namespace std;
using namespace chrono;

mutex cout_mutex;

struct PerIOData {
    OVERLAPPED overlapped;
    WSABUF wsabuf;
    char buffer[1413];
    sockaddr_in clientAddr;
    int addrLen;
};

const int MAX_PENDING = 256;

bool winsockStart() {
    WSADATA data;
    WORD version = MAKEWORD(2, 2);
    int wsOK = WSAStartup(version, &data);
    if (wsOK != 0) { cout << "Can't start Winsock: " << wsOK << endl; return false; }
    return true;
}

int UdpVeiwPort() {
    if (!winsockStart()) return 1;

    HANDLE iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    if (iocp == NULL) { cout << "Can't create IOCP: " << GetLastError() << endl; WSACleanup(); return 1; }

    SOCKET sock = WSASocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, WSA_FLAG_OVERLAPPED);
    if (sock == INVALID_SOCKET) {
        cout << "Can't create socket: " << WSAGetLastError() << endl;
        CloseHandle(iocp); WSACleanup(); return 1;
    }

    sockaddr_in serverHint;
    serverHint.sin_family = AF_INET;
    serverHint.sin_addr.S_un.S_addr = ADDR_ANY;
    serverHint.sin_port = htons(g_config->displayPort);
    if (bind(sock, (sockaddr*)&serverHint, sizeof(serverHint)) == SOCKET_ERROR) {
        cout << "Can't bind socket: " << WSAGetLastError() << endl;
        g_viewportThreadState.store(TS_ERROR);
        g_winError.store(AE_SOCKET);
        closesocket(sock); CloseHandle(iocp); WSACleanup(); return 1;
    }

    // Frames come from the Linux machine only: datagrams from any other address are dropped
    // before they take room in the ring.
    in_addr linuxAddr = {};
    inet_pton(AF_INET, g_config->linuxIP, &linuxAddr);
    const ULONG linuxIp = linuxAddr.S_un.S_addr;

    if (CreateIoCompletionPort((HANDLE)sock, iocp, 0, 0) == NULL) {
        cout << "Can't associate socket with IOCP: " << GetLastError() << endl;
        closesocket(sock); CloseHandle(iocp); WSACleanup(); return 1;
    }

    PerIOData* ioDatas[MAX_PENDING];
    for (int i = 0; i < MAX_PENDING; ++i) {
        ioDatas[i] = new PerIOData();
    }

    for (int i = 0; i < MAX_PENDING; ++i) {
        PerIOData* data = ioDatas[i];
        ZeroMemory(&data->overlapped, sizeof(OVERLAPPED));
        data->wsabuf.buf = data->buffer;
        data->wsabuf.len = sizeof(data->buffer);
        data->addrLen = sizeof(data->clientAddr);

        DWORD flags = 0;
        int res = WSARecvFrom(sock, &data->wsabuf, 1, NULL, &flags,
            (sockaddr*)&data->clientAddr, &data->addrLen,
            &data->overlapped, NULL);
        if (res == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING) {
            cout << "WSARecvFrom failed: " << WSAGetLastError() << endl;
            for (int j = 0; j < MAX_PENDING; ++j) delete ioDatas[j];
            closesocket(sock); CloseHandle(iocp); WSACleanup(); return 1;
        }
    }

    int num_threads = thread::hardware_concurrency();
    vector<thread> threads;
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back([iocp, sock, linuxIp]() {
            while (true) {
                DWORD bytes = 0;
                ULONG_PTR key = 0;
                LPOVERLAPPED ov = NULL;

                BOOL result = GetQueuedCompletionStatus(iocp, &bytes, &key, &ov, INFINITE);
                if (!result) {
                    if (ov == NULL) {
                        if (GetLastError() == ERROR_OPERATION_ABORTED) break;
                        continue;
                    }
                }

                if (ov) {
                    PerIOData* data = CONTAINING_RECORD(ov, PerIOData, overlapped);
                    // A failed receive (result FALSE) holds no datagram, or a cut-off one.
                    if (result && data->clientAddr.sin_addr.S_un.S_addr == linuxIp)
                        iocp_adapter.on_packet_received(data->buffer, bytes, data->clientAddr);

                    ZeroMemory(&data->overlapped, sizeof(OVERLAPPED));
                    data->addrLen = sizeof(data->clientAddr);
                    DWORD flags = 0;
                    WSARecvFrom(sock, &data->wsabuf, 1, NULL, &flags,
                        (sockaddr*)&data->clientAddr, &data->addrLen,
                        &data->overlapped, NULL);
                }
            }
        });
    }

    g_viewportThreadState.store(TS_RUNNING);

    for (auto& t : threads) t.detach();
    return 0;
}
