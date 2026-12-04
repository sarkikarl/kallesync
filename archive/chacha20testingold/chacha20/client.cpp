#include "chacha20_poly1305.hpp"
#include "key_manager.hpp"
#include <iostream>

// Stream 0 key is the only one saved - used for handshake/key exchange
const std::string PASSWORD = "my_secure_password";
const std::string KEYFILE = "client_keys.dat";

crypto::KeyStore keys;

// ===========================================================================
// NETWORK STUBS
// ===========================================================================

bool network_send(const std::vector<uint8_t>& data) {
    // TODO: sendto()
    return false;
}

bool network_receive(std::vector<uint8_t>& out_data) {
    // TODO: recvfrom()
    return false;
}

// ===========================================================================
// HANDSHAKE - generate and send stream keys to server
// ===========================================================================

bool send_handshake(const std::vector<uint32_t>& stream_ids) {
    // Generate random keys for each stream
    crypto::KeyStore export_keys;
    for (uint32_t id : stream_ids) {
        auto key = crypto::generate_key();
        keys.set_stream_key(id, key);
        export_keys.set_stream_key(id, key);
    }

    // Encrypt with stream 0 and send
    auto encrypted = export_keys.export_keys(stream_ids, keys.get_stream_key(0));
    auto msg = crypto::build_key_exchange_message(crypto::KeyExchangeMessageType::NEW_KEYS, encrypted);

    if (!network_send(msg)) {
        return false;
    }

    // Wait for confirmation
    std::vector<uint8_t> response;
    if (!network_receive(response)) {
        return false;
    }

    std::vector<uint8_t> payload;
    auto msg_type = crypto::parse_key_exchange_message(response, payload);
    return msg_type == crypto::KeyExchangeMessageType::KEYS_CONFIRMED;
}

// ===========================================================================
// STREAM SEND/RECEIVE
// ===========================================================================

bool stream_send(uint32_t stream_id, const std::vector<uint8_t>& data) {
    auto encrypted = keys.encrypt_stream(stream_id, data);
    return network_send(encrypted);
}

bool stream_receive(uint32_t stream_id, std::vector<uint8_t>& out_data) {
    std::vector<uint8_t> encrypted;
    if (!network_receive(encrypted)) {
        return false;
    }
    out_data = keys.decrypt_stream(stream_id, encrypted);
    return !out_data.empty();
}

// ===========================================================================
// KEY ROTATION - generate new keys and send to server
// ===========================================================================

bool initiate_key_rotation(const std::vector<uint32_t>& stream_ids) {
    std::map<uint32_t, std::vector<uint8_t>> new_keys;
    crypto::KeyStore export_keys;

    for (uint32_t id : stream_ids) {
        auto key = crypto::generate_key();
        new_keys[id] = key;
        export_keys.set_stream_key(id, key);
    }

    keys.set_pending(new_keys);

    auto encrypted = export_keys.export_keys(stream_ids, keys.get_stream_key(0));
    auto msg = crypto::build_key_exchange_message(crypto::KeyExchangeMessageType::NEW_KEYS, encrypted);

    if (!network_send(msg)) {
        return false;
    }

    std::vector<uint8_t> response;
    if (!network_receive(response)) {
        return false;
    }

    std::vector<uint8_t> payload;
    auto msg_type = crypto::parse_key_exchange_message(response, payload);

    if (msg_type != crypto::KeyExchangeMessageType::KEYS_CONFIRMED) {
        return false;
    }

    keys.commit_pending();
    return true;
}

// ===========================================================================
// USAGE EXAMPLE
// ===========================================================================

int main() {
    if (!keys.load(KEYFILE, PASSWORD)) {
        std::cerr << "Missing keyfile. Copy from server.\n";
        return 1;
    }

    // Handshake: generate and send keys for streams 1, 2, 3
    if (!send_handshake({ 1, 2, 3 })) {
        return 1;
    }

    // Streams 1, 2, 3 now usable on their ports/threads
    // stream_send(1, data);
    // stream_receive(2, data);

    // Rotate individual streams as needed
    // initiate_key_rotation({1});        // rotate stream 1 only
    // initiate_key_rotation({2, 3});     // rotate streams 2 and 3

    return 0;
}