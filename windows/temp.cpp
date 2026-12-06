#include "temp.h"
#include "udpServer.h"
#include "udpClient.h"
#include "protocol.h"
#include <cstring>
#include <cstdio>

HandshakeConfig tempHandshake(const char* ip,
    uint16_t sendPort,
    uint16_t recvPort,
    uint8_t  auth_key[crypto::KEY_SIZE],
    const char* username,
    const char* password,
    uint16_t kbmRecv,
    uint16_t audio,
    uint16_t display) {
    HandshakeConfig result = {};   // auth_ok = 0 until proven otherwise

    udpServer server = udpServerStart("any", recvPort, 1024);
    if (server.in == INVALID_SOCKET) {
        printf("Handshake: can't bind port %u — is another KalleSync running?\n", recvPort);
        return result;
    }
    udpClient client = udpClientStart(ip, sendPort);

    // Step 1: Send "KALLE\0\0\0" hello to Linux
    udpSend(KALLE_HELLO, KALLE_HELLO_LEN, client);

    // Step 2: Receive challenge from Linux
    while (!udpServerGet(server)) {}
    if (server.bytesReceived < (int)sizeof(HandshakeChallenge)) {
        printf("Handshake: challenge packet too short\n");
        udpServerCleanUp(server);
        udpClientCleanup(client);
        return result;
    }
    HandshakeChallenge chall;
    memcpy(&chall, server.buf, sizeof(chall));

    // Step 3: Build response — HMAC + encrypted login + our listen ports
    HandshakeResponse resp = {};
    crypto::compute_response(auth_key, chall.challenge, resp.response);

    LoginRequest loginReq = {};
    strncpy_s(loginReq.username, username, sizeof(loginReq.username) - 1);
    strncpy_s(loginReq.password, password, sizeof(loginReq.password) - 1);

    // Random counter so the nonce is never reused with the same password key
    uint64_t loginCtr;
    crypto::gen_random(reinterpret_cast<uint8_t*>(&loginCtr), sizeof(loginCtr));

    resp.login_enc_len = (uint16_t)crypto::encrypt_packet(
        auth_key,
        loginCtr, 99,   // stream_id 99 = login
        reinterpret_cast<const uint8_t*>(&loginReq), sizeof(loginReq),
        resp.login_enc);

    resp.winKbmRecv = kbmRecv;
    resp.winAudio = audio;
    resp.winDisplay = display;

    SecureZeroMemory(&loginReq, sizeof(loginReq));
    // auth_key is NOT wiped here — still needed to decrypt step 4

    udpSend(reinterpret_cast<const char*>(&resp), sizeof(resp), client);

    printf("Handshake: HMAC + credentials sent — waiting for server response...\n");
    printf("(This may take up to 60 seconds if a new Linux session needs to start)\n");

    // Step 4: Receive encrypted HandshakeConfig from Linux
    // Generous timeout — Linux may be doing PAM + GDM session creation
    DWORD timeout_ms = 90000;
    setsockopt(server.in, SOL_SOCKET, SO_RCVTIMEO,
        reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    if (!udpServerGet(server)) {
        printf("Handshake: timed out waiting for server response\n");
        udpServerCleanUp(server);
        udpClientCleanup(client);
        return result;
    }

    uint8_t dec[sizeof(HandshakeConfig)];
    size_t n = crypto::decrypt_packet(
        auth_key,
        reinterpret_cast<const uint8_t*>(server.buf),
        (size_t)server.bytesReceived,
        dec);

    udpServerCleanUp(server);
    udpClientCleanup(client);

    if (n != sizeof(HandshakeConfig)) {
        // Wrong shared password, or tampered/old-format packet
        printf("Handshake: can't decrypt server reply — wrong password?\n");
        return result;
    }
    memcpy(&result, dec, sizeof(HandshakeConfig));
    SecureZeroMemory(dec, sizeof(dec));

    if (!result.auth_ok) {
        printf("Handshake: server rejected authentication — wrong password\n");
        return result;
    }

    if (!result.login_ok) {
        const char* err = "unknown";
        switch (result.login_error) {
        case 1: err = "invalid username or password"; break;
        case 2: err = "failed to start GDM session"; break;
        case 3: err = "session creation timed out"; break;
        }
        printf("Handshake: login failed — %s\n", err);
        return result;
    }

    printf("Handshake: authenticated + logged in successfully.\n");
    return result;
}