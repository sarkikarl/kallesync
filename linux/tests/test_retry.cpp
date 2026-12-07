// Tests for retry.h, which the backend uses to wait up to 5 minutes for the screen size
// (TODO 012). Same logic, shorter times.

#include "retry.h"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

namespace {

using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

TEST(Retry, StopsAtTheFirstSuccess) {
    int calls = 0, waits = 0;
    const RetryResult r = retryFor(milliseconds(2000), milliseconds(10), milliseconds(1000),
                                   [&] { return ++calls == 3; }, [] { return true; },
                                   [&](milliseconds) { waits++; });
    EXPECT_EQ(r, RetryResult::Ok);
    EXPECT_EQ(calls, 3);
    EXPECT_EQ(waits, 1);   // after the first failure; the next report would be in 1 s
}

TEST(Retry, FirstTrySuccessNeverWaits) {
    int waits = 0;
    EXPECT_EQ(retryFor(milliseconds(1000), milliseconds(10), milliseconds(10), [] { return true; },
                       [] { return true; }, [&](milliseconds) { waits++; }),
              RetryResult::Ok);
    EXPECT_EQ(waits, 0);
}

TEST(Retry, GivesUpWhenTheTimeIsUp) {
    int calls = 0;
    std::vector<milliseconds> left;
    const Clock::time_point start = Clock::now();
    const RetryResult r = retryFor(milliseconds(300), milliseconds(50), milliseconds(100),
                                   [&] { calls++; return false; }, [] { return true; },
                                   [&](milliseconds l) { left.push_back(l); });
    const auto took = Clock::now() - start;
    EXPECT_EQ(r, RetryResult::TimedOut);
    EXPECT_GE(took, milliseconds(300));
    EXPECT_LT(took, milliseconds(450));
    EXPECT_GE(calls, 6);   // at 0, 50, ... 300 ms: the last one when the time runs out
    EXPECT_LE(calls, 8);
    ASSERT_GE(left.size(), 2u);   // about every 100 ms, with less left each time
    EXPECT_LE(left.size(), 4u);
    EXPECT_LE(left[0], milliseconds(300));
    EXPECT_LT(left[1], left[0]);
}

TEST(Retry, StopsQuicklyWhenAskedTo) {
    std::atomic<bool> running{true};
    std::thread stopper([&] {
        std::this_thread::sleep_for(milliseconds(150));
        running = false;
    });
    const Clock::time_point start = Clock::now();
    // Long interval: the stop must not wait for the next attempt.
    const RetryResult r = retryFor(milliseconds(60000), milliseconds(10000), milliseconds(10000),
                                   [] { return false; }, [&] { return running.load(); },
                                   [](milliseconds) {});
    const auto took = Clock::now() - start;
    stopper.join();
    EXPECT_EQ(r, RetryResult::Stopped);
    EXPECT_LT(took, milliseconds(400));
}

}  // namespace
