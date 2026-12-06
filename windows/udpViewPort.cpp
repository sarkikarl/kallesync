#include "config.h"
#include "threadStructures.h"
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

#pragma comment(lib, "turbojpeg.lib")
static HANDLE g_iocp = NULL;
static SOCKET g_sock = INVALID_SOCKET;

void renderFrame(const std::vector<uint8_t>& rawFrame, int width, int height);

struct FrameState {
    std::vector<unsigned char> data;
    std::vector<bool> chunk_received;
    int width = 0;   // set by the frame's metadata packet
    int height = 0;
    int pixel_format = TJPF_RGBA;
    uint32_t total_chunks = 0;
    uint32_t received_chunks = 0;
    bool metadata_received = false;
};

std::vector<FrameState> Frames(256);

std::chrono::high_resolution_clock::time_point g_last_call;
bool g_first_call = true;

// Decrypt the assembled encrypted frame blob into JPEG bytes.
// Returns empty vector if authentication fails.
static std::vector<uint8_t> decryptFrame(const FrameState& f) {
    if (f.data.size() <= crypto::OVERHEAD) return {};
    size_t plain_size = f.data.size() - crypto::OVERHEAD;
    std::vector<uint8_t> plain(plain_size);
    size_t dec = crypto::decrypt_packet(
        g_config->sessionKeys.captureKey,
        f.data.data(), f.data.size(),
        plain.data());
    if (dec != plain_size) return {};  // auth tag failed
    return plain;
}

std::vector<uint8_t> decompress_frame(const std::vector<uint8_t>& jpeg_data,
                                       int width, int height, int pixel_format) {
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
    tjhandle decompressor = tjInitDecompress();
    if (!decompressor) return raw_data;

    int bytes_per_pixel = tjPixelSize[pixel_format];
    int raw_size = width * height * bytes_per_pixel;
    raw_data.resize(raw_size);

    int ret = tjDecompress2(decompressor,
        jpeg_data.data(),
        (unsigned long)jpeg_data.size(),
        raw_data.data(),
        width, 0, height,
        TJPF_BGRX, TJFLAG_FASTDCT);

    tjDestroy(decompressor);
    if (ret != 0) raw_data.clear();
    return raw_data;
}

#pragma comment(lib, "ws2_32.lib")
#include "packet_pipeline.h"

using namespace PacketPipeline;

RingBuffer<8192> packet_ring;
IOCPAdapter iocp_adapter(&packet_ring);

int framecount = 0;

void resetFrame(uint32_t current_iteration) {
    Frames[current_iteration].data.clear();
    Frames[current_iteration].chunk_received.clear();
    Frames[current_iteration].total_chunks = 0;
    Frames[current_iteration].received_chunks = 0;
    Frames[current_iteration].metadata_received = false;
}

// Called when all chunks + metadata for a frame are ready.
// Decrypts then decompresses.
static void processCompleteFrame(uint32_t iteration) {
    FrameState& frame = Frames[iteration];
    auto jpeg = decryptFrame(frame);
    if (jpeg.empty()) {
        resetFrame(iteration);
        return;  // auth failed — drop frame
    }
    auto decompressed = decompress_frame(jpeg, frame.width, frame.height, frame.pixel_format);
    if (!decompressed.empty()) {
        renderFrame(decompressed, frame.width, frame.height);
    }
    resetFrame(iteration);
}

void process_packet(const Packet& p) {
    if (p.size < 1) return;
    uint8_t packet_type = static_cast<uint8_t>(p.data[0]);

    uint32_t current_iteration, chunk_index, total_chunks;
    memcpy(&current_iteration, p.data.data() + 1, 4);
    memcpy(&chunk_index,       p.data.data() + 5, 4);
    memcpy(&total_chunks,      p.data.data() + 9, 4);

    if (current_iteration >= Frames.size()) return;

    if (packet_type == 1 && p.size == 17) {
        // Metadata packet
        int width, height, pixel_format;
        memcpy(&current_iteration, p.data.data() + 1,  4);
        memcpy(&width,             p.data.data() + 5,  4);
        memcpy(&height,            p.data.data() + 9,  4);
        memcpy(&pixel_format,      p.data.data() + 13, 4);
        Frames[current_iteration].width            = width;
        Frames[current_iteration].height           = height;
        Frames[current_iteration].pixel_format     = pixel_format;
        Frames[current_iteration].metadata_received = true;

        if (Frames[current_iteration].received_chunks == Frames[current_iteration].total_chunks
            && Frames[current_iteration].total_chunks > 0) {
            processCompleteFrame(current_iteration);
        }
    }
    else if (packet_type == 0 && p.size > 13) {
        FrameState& frame = Frames[current_iteration];

        if (frame.total_chunks == 0) {
            frame.total_chunks = total_chunks;
            frame.data.resize(total_chunks * 1400);
            frame.chunk_received.resize(total_chunks, false);
        }

        if (chunk_index >= frame.chunk_received.size()) return;
        if (frame.chunk_received[chunk_index]) return;

        size_t chunk_size = p.size - 13;
        size_t offset = chunk_index * 1400;
        memcpy(frame.data.data() + offset, p.data.data() + 13, chunk_size);

        frame.chunk_received[chunk_index] = true;
        frame.received_chunks++;

        if (chunk_index == total_chunks - 1) {
            frame.data.resize(offset + chunk_size);
        }

        if (frame.received_chunks == total_chunks && frame.metadata_received) {
            processCompleteFrame(current_iteration);
        }
    }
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
        threads.emplace_back([iocp, sock]() {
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
