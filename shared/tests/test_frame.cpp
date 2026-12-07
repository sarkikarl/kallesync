// Tests for frame.h: putting frames back together from their chunks, and refusing chunks
// that would make the viewer write out of bounds or hold unbounded memory. Run them under
// the linux-asan preset as well: most of the point is that nothing reads or writes where
// it shouldn't.

#include "frame.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;
using Clock = frame::Assembler::Clock;

Bytes blob(size_t n, uint8_t seed) {
    Bytes b(n);
    for (size_t i = 0; i < n; i++) b[i] = uint8_t(seed + i * 7);
    return b;
}

Bytes chunk(uint32_t number, uint32_t index, uint32_t count, const uint8_t* data, size_t n) {
    Bytes d(frame::CHUNK_HEADER + n);
    frame::write_header(d.data(), number, index, count);
    std::copy(data, data + n, d.begin() + frame::CHUNK_HEADER);
    return d;
}

// The datagrams Linux sends for one encrypted frame.
std::vector<Bytes> split(const Bytes& b, uint32_t number) {
    const uint32_t count = uint32_t((b.size() + frame::CHUNK_DATA - 1) / frame::CHUNK_DATA);
    std::vector<Bytes> out;
    for (uint32_t i = 0; i < count; i++) {
        const size_t off = size_t(i) * frame::CHUNK_DATA;
        out.push_back(chunk(number, i, count, b.data() + off, std::min(frame::CHUNK_DATA, b.size() - off)));
    }
    return out;
}

bool add(frame::Assembler& a, const Bytes& d, Clock::time_point t) {
    return a.add(d.data(), d.size(), t);
}

const Clock::time_point t0 = Clock::time_point() + std::chrono::hours(1);

TEST(FrameAssembler, InOrder) {
    frame::Assembler a;
    for (size_t size : {size_t(1), size_t(1399), size_t(1400), size_t(1401), size_t(500000)}) {
        const Bytes b = blob(size, uint8_t(size));
        const std::vector<Bytes> chunks = split(b, 7);
        for (size_t i = 0; i < chunks.size(); i++) {
            const bool done = add(a, chunks[i], t0);
            EXPECT_EQ(done, i + 1 == chunks.size()) << size;
        }
        EXPECT_EQ(a.frame(), b) << size;
        EXPECT_EQ(a.bytesHeld(), 0u);
    }
}

TEST(FrameAssembler, AnyOrderWithRepeats) {
    frame::Assembler a;
    const Bytes b = blob(100000, 3);
    std::vector<Bytes> chunks = split(b, 200);
    std::vector<Bytes> sent = chunks;
    sent.insert(sent.end(), chunks.begin(), chunks.begin() + 10);   // some twice
    std::shuffle(sent.begin(), sent.end(), std::mt19937(42));
    int completed = 0;
    for (const Bytes& c : sent)
        if (add(a, c, t0)) {
            completed++;
            EXPECT_EQ(a.frame(), b);
        }
    EXPECT_EQ(completed, 1);
}

TEST(FrameAssembler, InterleavedFrames) {
    frame::Assembler a;
    const Bytes b1 = blob(30000, 1), b2 = blob(20000, 2);
    const std::vector<Bytes> c1 = split(b1, 10), c2 = split(b2, 11);
    std::vector<Bytes> done;
    for (size_t i = 0; i < std::max(c1.size(), c2.size()); i++) {
        if (i < c1.size() && add(a, c1[i], t0)) done.push_back(a.frame());
        if (i < c2.size() && add(a, c2[i], t0)) done.push_back(a.frame());
    }
    ASSERT_EQ(done.size(), 2u);
    EXPECT_EQ(done[0], b2);   // the smaller frame completes first
    EXPECT_EQ(done[1], b1);
}

TEST(FrameAssembler, RefusesBadHeaders) {
    frame::Assembler a;
    const Bytes data = blob(frame::CHUNK_DATA + 1, 9);
    auto refused = [&](Bytes d) { return !add(a, d, t0); };

    EXPECT_TRUE(refused(Bytes(frame::CHUNK_HEADER, 0))) << "header only";
    EXPECT_TRUE(refused(chunk(1, 0, 1, data.data(), frame::CHUNK_DATA + 1))) << "too long";
    Bytes meta = chunk(1, 0, 1, data.data(), 4);
    meta[0] = 1;   // the old unauthenticated metadata packet
    EXPECT_TRUE(refused(meta));
    EXPECT_TRUE(refused(chunk(frame::NUMBERS, 0, 1, data.data(), 10))) << "frame number";
    EXPECT_TRUE(refused(chunk(1, 0, 0, data.data(), 10))) << "no chunks";
    EXPECT_TRUE(refused(chunk(1, 5, 5, data.data(), 10))) << "index past the end";
    EXPECT_TRUE(refused(chunk(1, 0, frame::MAX_CHUNKS + 1, data.data(), frame::CHUNK_DATA))) << "too many chunks";
    EXPECT_TRUE(refused(chunk(1, 0, 0xffffffffu, data.data(), frame::CHUNK_DATA))) << "count overflows";
    EXPECT_TRUE(refused(chunk(1, 0, 3, data.data(), frame::CHUNK_DATA - 1))) << "short middle chunk";
    EXPECT_EQ(a.bytesHeld(), 0u);
}

// The old viewer trusted each chunk's count: one forged chunk with a smaller count shrank
// the buffer, and the next real chunk was written past its end.
TEST(FrameAssembler, ForgedCountMidFrameCostsOnlyThatFrame) {
    frame::Assembler a;
    const Bytes b = blob(50000, 4);
    const std::vector<Bytes> chunks = split(b, 30);
    const Bytes tiny = blob(10, 5);
    for (size_t i = 0; i < chunks.size(); i++) {
        if (i == chunks.size() / 2) {
            // Halfway through, a forged one-chunk "frame" with the same number. It completes
            // on its own (and would then fail to decrypt) and drops the real frame.
            EXPECT_TRUE(add(a, chunk(30, 0, 1, tiny.data(), tiny.size()), t0));
            EXPECT_EQ(a.frame(), tiny);
        }
        EXPECT_FALSE(add(a, chunks[i], t0));   // the real frame can no longer complete
    }
    // The next frames are fine.
    const Bytes next = blob(40000, 6);
    bool done = false;
    for (const Bytes& c : split(next, 31)) done = add(a, c, t0);
    EXPECT_TRUE(done);
    EXPECT_EQ(a.frame(), next);
}

TEST(FrameAssembler, MemoryIsBoundedUnderForgedFrameStarts) {
    frame::Assembler a;
    const Bytes data = blob(frame::CHUNK_DATA, 7);
    // One chunk each of 256 forged, as large as allowed frames.
    for (uint32_t n = 0; n < frame::NUMBERS; n++)
        EXPECT_FALSE(add(a, chunk(n, 0, frame::MAX_CHUNKS, data.data(), data.size()), t0));
    EXPECT_LE(a.bytesHeld(), frame::Assembler::SLOTS * size_t(frame::MAX_CHUNKS) * frame::CHUNK_DATA);
    // A real frame still gets through.
    const Bytes b = blob(70000, 8);
    bool done = false;
    for (const Bytes& c : split(b, 99)) done = add(a, c, t0);
    EXPECT_TRUE(done);
    EXPECT_EQ(a.frame(), b);
}

TEST(FrameAssembler, StaleFrameIsNotMixedIntoANewOne) {
    frame::Assembler a;
    const Bytes old = blob(10000, 1), fresh = blob(10000, 2);   // same size: same chunk count
    std::vector<Bytes> oldChunks = split(old, 5);
    oldChunks.pop_back();   // a lost chunk: the old frame never completes
    for (const Bytes& c : oldChunks) EXPECT_FALSE(add(a, c, t0));

    // 256 frames later, the number comes round again.
    const Clock::time_point later = t0 + std::chrono::seconds(4);
    const std::vector<Bytes> freshChunks = split(fresh, 5);
    for (size_t i = 0; i + 1 < freshChunks.size(); i++) EXPECT_FALSE(add(a, freshChunks[i], later)) << i;
    EXPECT_TRUE(add(a, freshChunks.back(), later));
    EXPECT_EQ(a.frame(), fresh);
}

TEST(FrameAssembler, GivesUpAFrameAfterAWhile) {
    frame::Assembler a;
    const Bytes b = blob(5000, 3);
    const std::vector<Bytes> chunks = split(b, 1);
    EXPECT_FALSE(add(a, chunks[0], t0));
    EXPECT_GT(a.bytesHeld(), 0u);
    // The rest only after STALE: it starts a new frame, which then lacks chunk 0.
    for (size_t i = 1; i < chunks.size(); i++)
        EXPECT_FALSE(add(a, chunks[i], t0 + frame::Assembler::STALE));
}

}  // namespace
