#pragma once
// Video frames on the wire. Linux (linux/udp.cpp) encrypts each JPEG frame as one packet
// (crypto::encrypt_packet with the capture key, stream 0) and sends that packet in chunks,
// one UDP datagram each:
//
//   [type:1 = 0][frame number:4][chunk index:4][chunk count:4][up to 1400 bytes of the packet]
//
// Numbers are in the byte order of both sides (little-endian x86-64), like the rest of the
// protocol. Every chunk but the last carries exactly CHUNK_DATA bytes. Frame numbers count
// 0..NUMBERS-1, then start again at 0.
//
// The frame's size and everything else about it is in the JPEG, inside the encryption.
// (Versions before handshake 2 also sent a "metadata" datagram, type 1, with the size in the
// clear, which anyone could forge. It is gone.)
//
// Only the encrypted frame is authenticated, not the chunk headers. A forged chunk can spoil
// the frame it lands in (the frame then fails to decrypt and is dropped), but Assembler
// checks every header, so it can't make the viewer write out of bounds or hold more than
// SLOTS frames of memory. The viewer builds this; tests run it on Linux.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace frame {

constexpr size_t   CHUNK_HEADER = 13;
constexpr size_t   CHUNK_DATA   = 1400;
constexpr size_t   CHUNK_MAX    = CHUNK_HEADER + CHUNK_DATA;   // 1413: largest datagram
constexpr uint8_t  TYPE_CHUNK   = 0;
constexpr uint32_t NUMBERS      = 256;           // frame numbers 0..255
constexpr size_t   MAX_BYTES    = 32u << 20;     // largest encrypted frame: 32 MiB
constexpr uint32_t MAX_CHUNKS   = uint32_t((MAX_BYTES + CHUNK_DATA - 1) / CHUNK_DATA);
constexpr int      MAX_SIDE     = 16384;         // largest width or height the viewer decodes

// Linux: writes a chunk header into the first CHUNK_HEADER bytes of out.
inline void write_header(uint8_t* out, uint32_t number, uint32_t index, uint32_t count) {
    out[0] = TYPE_CHUNK;
    memcpy(out + 1, &number, 4);
    memcpy(out + 5, &index, 4);
    memcpy(out + 9, &count, 4);
}

// Viewer: puts frames back together from their chunks, in any order.
class Assembler {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t SLOTS = 4;   // frames being put together at the same time
    // A frame still missing chunks this long after its first one came is given up. On a LAN
    // a whole frame arrives within a few milliseconds.
    static constexpr Clock::duration STALE = std::chrono::seconds(1);

    // Adds one received datagram, `now` being when it came in. True when it completed a
    // frame: frame() then holds the encrypted packet until the next call. Datagrams that
    // aren't a valid chunk are ignored.
    bool add(const uint8_t* datagram, size_t len, Clock::time_point now) {
        if (len <= CHUNK_HEADER || len > CHUNK_MAX || datagram[0] != TYPE_CHUNK) return false;
        uint32_t number, index, count;
        memcpy(&number, datagram + 1, 4);
        memcpy(&index, datagram + 5, 4);
        memcpy(&count, datagram + 9, 4);
        const size_t n = len - CHUNK_HEADER;
        if (number >= NUMBERS || count == 0 || count > MAX_CHUNKS || index >= count) return false;
        const bool last = index == count - 1;
        if (!last && n != CHUNK_DATA) return false;

        Slot* s = find(number, count, now);
        if (s->have[index]) return false;   // a repeat
        memcpy(s->data.data() + size_t(index) * CHUNK_DATA, datagram + CHUNK_HEADER, n);
        s->have[index] = 1;
        if (last) s->lastLen = n;
        if (++s->received < s->count) return false;

        s->data.resize(size_t(s->count - 1) * CHUNK_DATA + s->lastLen);
        done_.swap(s->data);   // the slot keeps the old buffer for its next frame
        s->used = false;
        return true;
    }

    // The frame add() just completed.
    const std::vector<uint8_t>& frame() const { return done_; }

    // Bytes held for frames still being put together (for tests).
    size_t bytesHeld() const {
        size_t total = 0;
        for (const Slot& s : slots_)
            if (s.used) total += s.data.size();
        return total;
    }

private:
    struct Slot {
        bool                 used = false;
        uint32_t             number = 0;
        uint32_t             count = 0;      // chunks in the frame
        uint32_t             received = 0;   // chunks so far
        size_t               lastLen = 0;    // length of the last chunk, once it came
        Clock::time_point    started;        // when its first chunk came
        std::vector<uint8_t> data;           // count * CHUNK_DATA bytes
        std::vector<uint8_t> have;           // 1 per chunk received
    };

    // The slot for this frame, or a newly started one.
    Slot* find(uint32_t number, uint32_t count, Clock::time_point now) {
        for (Slot& s : slots_)
            if (s.used && s.number == number && s.count == count && now - s.started < STALE)
                return &s;
        // Not being put together yet. A slot with the same number belongs to an older frame
        // (numbers wrap) or held forged chunks, and a stale one won't complete: free them.
        Slot* pick = nullptr;
        for (Slot& s : slots_) {
            if (s.used && (s.number == number || now - s.started >= STALE)) s.used = false;
            if (!s.used && !pick) pick = &s;
        }
        if (!pick) {   // all busy: give up the oldest frame
            pick = &slots_[0];
            for (Slot& s : slots_)
                if (s.started < pick->started) pick = &s;
        }
        pick->used = true;
        pick->number = number;
        pick->count = count;
        pick->received = 0;
        pick->lastLen = 0;
        pick->started = now;
        pick->data.resize(size_t(count) * CHUNK_DATA);
        pick->have.assign(count, 0);
        return pick;
    }

    std::array<Slot, SLOTS> slots_;
    std::vector<uint8_t>    done_;
};

}  // namespace frame
