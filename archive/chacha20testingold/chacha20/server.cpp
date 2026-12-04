#include "chacha20_poly1305.hpp"
#include "key_manager.hpp"
#include <iostream>
#include "udpServer.h"
#include "udpClient.h"
#include <thread>
#include <chrono>
// Stream 0 key is the only one saved - used for handshake/key exchange
const std::string PASSWORD = "my_secure_password";
const std::string KEYFILE = "server_keys.dat";

crypto::KeyStore keys;

// ===========================================================================
// NETWORK STUBS
// ===========================================================================

bool network_send(const std::vector<uint8_t>& data, udpClient& client) {
    udpSend(reinterpret_cast<const char*>(data.data()), data.size(), client);
    return true;
}

bool network_receive(std::vector<uint8_t>& out_data, udpServer& server) {
    while(!udpServerGet(server)){
        std::cout << "waiting for client\n";
    }
    std::cout << server.buf << "\n";
    out_data.assign(server.buf, server.buf + server.bytesReceived);
    return true;
}

// ===========================================================================
// SETUP (run once, copy keyfile to client)
// ===========================================================================

bool setup_stream0() {
    crypto::KeyStore initial;
    initial.generate_stream_key(0);
    if (!initial.save(KEYFILE, PASSWORD)) {
        return false;
    }
    std::cout << "Stream 0 key saved to: " << KEYFILE << "\n";
    std::cout << "Copy to client as client_keys.dat\n";
    return true;
}

// ===========================================================================
// HANDSHAKE - receive stream keys from client
// ===========================================================================

bool receive_handshake(const std::vector<uint32_t>& expected_stream_ids, udpServer &server, udpClient &client) {
    std::vector<uint8_t> packet;
    if (!network_receive(packet, server)) {
        return false;
    }

    std::vector<uint8_t> payload;
    auto msg_type = crypto::parse_key_exchange_message(packet, payload);

    if (msg_type != crypto::KeyExchangeMessageType::NEW_KEYS) {
        return false;
    }

    auto imported = keys.import_keys(payload, keys.get_stream_key(0));
    if (imported.size() != expected_stream_ids.size()) {
        return false;
    }

    auto confirm = crypto::build_key_exchange_message(crypto::KeyExchangeMessageType::KEYS_CONFIRMED);
    return network_send(confirm, client);
}

// ===========================================================================
// STREAM SEND/RECEIVE
// ===========================================================================

bool stream_send(uint32_t stream_id, const std::vector<uint8_t>& data, udpClient&client) {
    auto encrypted = keys.encrypt_stream(stream_id, data);
    return network_send(encrypted, client);
}

bool stream_receive(uint32_t stream_id, std::vector<uint8_t>& out_data, udpServer& server) {
    std::vector<uint8_t> encrypted;
    if (!network_receive(encrypted, server)) {
        return false;
    }
    std::cout << "Stream " << stream_id << ": " << std::string(encrypted.begin(), encrypted.end()) << "\n";
    out_data = keys.decrypt_stream(stream_id, encrypted);
    return !out_data.empty();
}

// ===========================================================================
// KEY ROTATION - receive new keys from client
// ===========================================================================

bool receive_key_rotation(udpServer& server, udpClient& client) {
    std::vector<uint8_t> packet;
    if (!network_receive(packet, server)) {
        return false;
    }

    std::vector<uint8_t> payload;
    auto msg_type = crypto::parse_key_exchange_message(packet, payload);

    if (msg_type != crypto::KeyExchangeMessageType::NEW_KEYS) {
        return false;
    }

    auto imported = keys.import_keys(payload, keys.get_stream_key(0));
    if (imported.empty()) {
        return false;
    }

    auto confirm = crypto::build_key_exchange_message(crypto::KeyExchangeMessageType::KEYS_CONFIRMED);
    return network_send(confirm, client);
}

// ===========================================================================
// USAGE EXAMPLE
// ===========================================================================

int main(int argc, char* argv[]) {
    if (argc > 1 && std::string(argv[1]) == "--setup") {
        return setup_stream0() ? 0 : 1;
    }

    if (!keys.load(KEYFILE, PASSWORD)) {
        std::cerr << "Run with --setup first\n";
        return 1;
    }

    udpServer server1 = udpServerStart("any", 55054, 256);
    udpClient client1 = udpClientStart("192.168.1.101", 55053);

    std::cout << "made it passed udp init\n";
    if (!receive_handshake({ 1, 2, 3 }, server1, client1)) {
        return 1;
    }
    std::cout << "made it passed handshake\n";

    udpServer serverS1 = udpServerStart("any", 55055, 1024);
    udpClient clientS1 = udpClientStart("192.168.1.101", 55056);
    udpServer serverS2 = udpServerStart("any", 55057, 1024);
    udpClient clientS2 = udpClientStart("192.168.1.101", 55058);
    udpClient clientS3 = udpClientStart("192.168.1.101", 55060);

    std::thread t1([&]() {
        while (true) {
            std::vector<uint8_t> data;
            stream_receive(1, data, serverS1);
            std::cout << "Stream 1: " << std::string(data.begin(), data.end()) << "\n";
            data[1] = data[1] + 13;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            stream_send(1, data, clientS1);
        }
    });

    std::thread t2([&]() {
        while (true) {
            std::vector<uint8_t> data = { 'W', 'o', 'r', 'l', 'd' };
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            stream_send(2, data, clientS2);
            stream_receive(2, data, serverS2);
            std::cout << "Stream 2: " << std::string(data.begin(), data.end()) << "\n";
        }
    });

    std::thread t3([&]() {
        while (true) {
            static uint32_t iterations = 1;
            std::string str = "Strm3Iterations: " + std::to_string(iterations);
            std::vector<uint8_t> data;
            data.insert(data.end(), str.begin(), str.end());
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            stream_send(3, data, clientS3);
            iterations++;
        }
    });

    t1.join();
    t2.join();
    t3.join();

    return 0;
}