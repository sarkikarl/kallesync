#include "chacha20_poly1305.hpp"
#include "key_manager.hpp"
#include <iostream>
#include <cassert>
#include <iomanip>
#include <chrono>
#include <random>
// Simulated network send/receive (replace with actual UDP in your code)
std::vector<uint8_t> network_buffer;

void print_bytes(const uint8_t* data, size_t len, const std::string& label) {
    std::cout << label << ": ";
    for (size_t i = 0; i < len; i++) {
        std::cout << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(data[i]) << " ";
    }
    std::cout << std::dec << "\n";
}

void simulate_send(const std::vector<uint8_t>& data) {
    network_buffer = data;
}

std::vector<uint8_t> simulate_receive() {
    return network_buffer;
}

int main() {
    const std::string password = "my_secure_password";
    const std::string client_keyfile = "client_keys.dat";
    const std::string server_keyfile = "server_keys.dat";

    std::cout << "=== KeyStore Test ===\n\n";

    // ========================================================================
    // Initial Setup (first time - both sides generate matching keys)
    // ========================================================================
    std::cout << "--- Initial Setup ---\n";
    {
        crypto::KeyStore initial;

        // Generate stream 0 (control stream for key exchange)
        initial.generate_stream_key(0);

        // Generate additional streams for data
        initial.generate_stream_key(1);  // e.g., bidirectional stream A
        initial.generate_stream_key(2);  // e.g., bidirectional stream B
        initial.generate_stream_key(3);  // e.g., unidirectional stream

        // Save to both client and server (in reality, distribute securely)
        initial.save(client_keyfile, password);
        initial.save(server_keyfile, password);

        std::cout << "Created initial keys for " << initial.stream_count() << " streams\n";
        std::cout << "Saved to: " << client_keyfile << " and " << server_keyfile << "\n\n";
    }

    // ========================================================================
    // Runtime: Client and Server load their keys
    // ========================================================================
    std::cout << "--- Runtime Load ---\n";

    crypto::KeyStore client_keys;
    crypto::KeyStore server_keys;

    if (!client_keys.load(client_keyfile, password)) {
        std::cerr << "Client failed to load keys\n";
        return 1;
    }
    std::cout << "Client loaded " << client_keys.stream_count() << " stream keys\n";

    if (!server_keys.load(server_keyfile, password)) {
        std::cerr << "Server failed to load keys\n";
        return 1;
    }
    std::cout << "Server loaded " << server_keys.stream_count() << " stream keys\n\n";

    // ========================================================================
    // Test: Encrypt/decrypt on a data stream (using counter-based nonce)
    // ========================================================================
    std::cout << "--- Data Stream Test (stream 1) ---\n";
    {
        std::vector<uint8_t> message = { 'H', 'e', 'l', 'l', 'o' };

        // Client encrypts using stream's counter-based nonce
        auto encrypted = client_keys.encrypt_stream(1, message);

        // Server decrypts (nonce read from packet)
        auto decrypted = server_keys.decrypt_stream(1, encrypted);

        bool ok = (message == decrypted);
        std::cout << "Encrypt/decrypt test: " << (ok ? "PASSED" : "FAILED") << "\n";

        // Show nonce counter incrementing
        std::cout << "Client stream 1 nonce counter: " << client_keys.get_nonce_counter(1) << "\n";

        // Send more messages, counter increments
        client_keys.encrypt_stream(1, message);
        client_keys.encrypt_stream(1, message);
        std::cout << "After 2 more encrypts: " << client_keys.get_nonce_counter(1) << "\n\n";
    }

    // ========================================================================
    // Key Rotation Flow (after connection confirmation)
    // ========================================================================
    std::cout << "--- Key Rotation Flow ---\n";

    // Step 1: Client generates new keys for all streams
    std::cout << "1. Client generates new keys...\n";

    std::map<uint32_t, std::vector<uint8_t>> new_keys;
    for (uint32_t id : client_keys.get_stream_ids()) {
        new_keys[id] = crypto::generate_key();
    }

    // Store as pending on client (not saved until server confirms)
    client_keys.set_pending(new_keys);

    // Step 2: Client exports new keys encrypted with current stream 0 key
    std::cout << "2. Client exports new keys encrypted with stream 0...\n";

    // Build a temporary KeyStore to export from
    crypto::KeyStore export_temp;
    for (const auto& pair : new_keys) {
        export_temp.set_stream_key(pair.first, pair.second);
    }

    std::vector<uint32_t> all_ids = client_keys.get_stream_ids();
    auto encrypted_keys = export_temp.export_keys(all_ids, client_keys.get_stream_key(0));

    // Build protocol message
    auto key_msg = crypto::build_key_exchange_message(
        crypto::KeyExchangeMessageType::NEW_KEYS,
        encrypted_keys
    );

    // Step 3: Send to server (simulated)
    std::cout << "3. Client sends encrypted keys to server...\n";
    simulate_send(key_msg);

    // Step 4: Server receives and processes
    std::cout << "4. Server receives and decrypts new keys...\n";

    auto received_msg = simulate_receive();
    std::vector<uint8_t> payload;
    auto msg_type = crypto::parse_key_exchange_message(received_msg, payload);

    if (msg_type == crypto::KeyExchangeMessageType::NEW_KEYS) {
        // Decrypt with current stream 0 key
        auto imported_ids = server_keys.import_keys(payload, server_keys.get_stream_key(0));
        std::cout << "   Server imported " << imported_ids.size() << " new keys\n";

        // Step 5: Server saves and sends confirmation
        std::cout << "5. Server saves new keys...\n";
        server_keys.save(server_keyfile, password);

        auto confirm_msg = crypto::build_key_exchange_message(
            crypto::KeyExchangeMessageType::KEYS_CONFIRMED
        );
        simulate_send(confirm_msg);
    }

    // Step 6: Client receives confirmation and commits
    std::cout << "6. Client receives confirmation...\n";

    auto confirm_received = simulate_receive();
    auto confirm_type = crypto::parse_key_exchange_message(confirm_received, payload);

    if (confirm_type == crypto::KeyExchangeMessageType::KEYS_CONFIRMED) {
        std::cout << "7. Client commits pending keys and saves...\n";
        client_keys.commit_pending();
        client_keys.save(client_keyfile, password);
    }

    // ========================================================================
    // Verify: Both sides now have matching new keys
    // ========================================================================
    std::cout << "\n--- Verify New Keys ---\n";
    {
        std::vector<uint8_t> message = { 'T', 'e', 's', 't' };

        // Client encrypts with new stream 1 key (counter reset to 0 with new key)
        auto encrypted = client_keys.encrypt_stream(1, message);

        // Server decrypts with new stream 1 key
        auto decrypted = server_keys.decrypt_stream(1, encrypted);

        bool ok = (message == decrypted);
        std::cout << "New keys work: " << (ok ? "PASSED" : "FAILED") << "\n";
        std::cout << "Counter after key rotation: " << client_keys.get_nonce_counter(1) << "\n";
    }

    // ========================================================================
    // Test: Wrong password
    // ========================================================================
    std::cout << "\n--- Wrong Password Test ---\n";
    {
        crypto::KeyStore bad_load;
        bool loaded = bad_load.load(client_keyfile, "wrong_password");
        std::cout << "Wrong password rejected: " << (!loaded ? "PASSED" : "FAILED") << "\n";
    }

    // ========================================================================
    // Test: Passing additional stream keys dynamically
    // ========================================================================
    std::cout << "\n--- Dynamic Stream Key Test ---\n";
    {
        // Client needs a new stream (e.g., stream 10)
        client_keys.generate_stream_key(10);

        // Export just the new stream key
        crypto::KeyStore single_export;
        single_export.set_stream_key(10, client_keys.get_stream_key(10));

        auto single_encrypted = single_export.export_keys({ 10 }, client_keys.get_stream_key(0));

        // Server imports it
        server_keys.import_keys(single_encrypted, server_keys.get_stream_key(0));

        // Test it works using stream API
        std::vector<uint8_t> msg = { 'N', 'e', 'w' };
        auto enc = client_keys.encrypt_stream(10, msg);
        auto dec = server_keys.decrypt_stream(10, enc);

        bool ok = (msg == dec);
        std::cout << "Dynamic stream 10: " << (ok ? "PASSED" : "FAILED") << "\n";
        std::cout << "Stream 10 nonce counter: " << client_keys.get_nonce_counter(10) << "\n";
    }

    // Cleanup test files
   std::remove(client_keyfile.c_str());
   std::remove(server_keyfile.c_str());

    std::cout << "\n=== All Tests Complete ===\n";
    return 0;
}
/*#include "chacha20_poly1305.hpp"
#include <iostream>
#include <chrono>
#include <iomanip>
#include <random>

int main() {

    // Generate a key
    auto key = crypto::generate_key();

    std::cout << "=== ChaCha20-Poly1305 Test ===\n\n";
    std::cout << "Key size:   " << crypto::KEY_SIZE << " bytes\n";
    std::cout << "Nonce size: " << crypto::NONCE_SIZE << " bytes\n";
    std::cout << "Tag size:   " << crypto::TAG_SIZE << " bytes\n";
    std::cout << "Overhead:   " << crypto::OVERHEAD << " bytes per packet\n\n";

    // --- Basic functionality test ---
    {
        std::vector<uint8_t> message = { 'H','e','l','l','o',' ','W','o','r','l','d' };

        auto encrypted = crypto::encrypt(message, key);
        auto decrypted = crypto::decrypt(encrypted, key);

        bool match = (message == decrypted);
        std::cout << "Basic test: " << (match ? "PASSED" : "FAILED") << "\n";

        if (!match) {
            return 1;
        }
    }

    // --- Tamper detection test ---
    {
        std::vector<uint8_t> message = { 'S','e','c','r','e','t' };
        auto encrypted = crypto::encrypt(message, key);

        // Tamper with ciphertext
        encrypted[crypto::NONCE_SIZE + 2] ^= 0x01;

        bool caught = false;
        try {
            crypto::decrypt(encrypted, key);
        }
        catch (const std::runtime_error&) {
            caught = true;
        }

        std::cout << "Tamper detection: " << (caught ? "PASSED" : "FAILED") << "\n";

        if (!caught) {
            return 1;
        }
    }

    // --- AAD test ---
    {
        std::vector<uint8_t> message = { 'D','a','t','a' };
        std::vector<uint8_t> header = { 0x01, 0x02, 0x03 };  // authenticated but not encrypted

        auto encrypted = crypto::encrypt(message, key, header);
        auto decrypted = crypto::decrypt(encrypted, key, header);

        bool match = (message == decrypted);
        std::cout << "AAD test: " << (match ? "PASSED" : "FAILED") << "\n";

        // Verify wrong AAD fails
        std::vector<uint8_t> wrong_header = { 0x01, 0x02, 0x04 };
        bool caught = false;
        try {
            crypto::decrypt(encrypted, key, wrong_header);
        }
        catch (const std::runtime_error&) {
            caught = true;
        }

        std::cout << "AAD tamper detection: " << (caught ? "PASSED" : "FAILED") << "\n";
    }

    // --- Performance benchmark ---
    std::cout << "\n=== Performance Benchmark ===\n";

    constexpr size_t DATA_SIZE = 3 * 1024 * 1024;  // 3 MB
    constexpr int ITERATIONS = 100;

    std::vector<uint8_t> data(DATA_SIZE);
    std::random_device rd;
    for (size_t i = 0; i < DATA_SIZE; i++) {
        data[i] = static_cast<uint8_t>(rd());
    }

    // Warm up
    auto encrypted = crypto::encrypt(data, key);
    auto decrypted = crypto::decrypt(encrypted, key);

    // Benchmark encryption
    auto enc_start = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < ITERATIONS; i++) {
        encrypted = crypto::encrypt(data, key);
    }
    auto enc_end = std::chrono::high_resolution_clock::now();

    double enc_ms = std::chrono::duration<double, std::milli>(enc_end - enc_start).count() / ITERATIONS;
    double enc_throughput = (DATA_SIZE / (1024.0 * 1024.0)) / (enc_ms / 1000.0);

    // Benchmark decryption
    auto dec_start = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < ITERATIONS; i++) {
        decrypted = crypto::decrypt(encrypted, key);
    }
    auto dec_end = std::chrono::high_resolution_clock::now();

    double dec_ms = std::chrono::duration<double, std::milli>(dec_end - dec_start).count() / ITERATIONS;
    double dec_throughput = (DATA_SIZE / (1024.0 * 1024.0)) / (dec_ms / 1000.0);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "\nData size: 3 MB\n";
    std::cout << "Target:    < 5 ms\n\n";

    std::cout << "Encryption:\n";
    std::cout << "  Time:       " << enc_ms << " ms\n";
    std::cout << "  Throughput: " << enc_throughput << " MB/s\n";
    std::cout << "  Status:     " << (enc_ms < 5.0 ? "MEETS TARGET" : "TOO SLOW") << "\n\n";

    std::cout << "Decryption:\n";
    std::cout << "  Time:       " << dec_ms << " ms\n";
    std::cout << "  Throughput: " << dec_throughput << " MB/s\n";
    std::cout << "  Status:     " << (dec_ms < 5.0 ? "MEETS TARGET" : "TOO SLOW") << "\n";

    return 0;
}*/