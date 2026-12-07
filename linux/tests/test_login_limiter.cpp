// Tests for loginLimiter.h: two failed logins from an address within 5 minutes lock it out
// for 5 minutes (TODO 015).

#include "loginLimiter.h"

#include <gtest/gtest.h>

namespace {

using Clock = LoginLimiter::Clock;
using std::chrono::minutes;
using std::chrono::seconds;

const Clock::time_point t0 = Clock::time_point() + std::chrono::hours(10);
constexpr uint32_t A = 0xc0a80165;   // 192.168.1.101
constexpr uint32_t B = 0xc0a80166;   // 192.168.1.102

TEST(LoginLimiter, SecondFailureLocksOutForFiveMinutes) {
    LoginLimiter l;
    EXPECT_EQ(l.lockedFor(A, t0), 0);
    EXPECT_EQ(l.fail(A, t0), 1);                 // one attempt left
    EXPECT_EQ(l.lockedFor(A, t0), 0);
    EXPECT_EQ(l.fail(A, t0 + seconds(10)), 0);   // locked out
    EXPECT_EQ(l.lockedFor(A, t0 + seconds(10)), 300);
    EXPECT_EQ(l.lockedFor(A, t0 + seconds(11)), 299);
    EXPECT_EQ(l.lockedFor(A, t0 + seconds(309) + std::chrono::milliseconds(500)), 1);   // rounds up
    EXPECT_EQ(l.lockedFor(A, t0 + seconds(310)), 0);
}

TEST(LoginLimiter, AfterTheLockoutTwoNewAttempts) {
    LoginLimiter l;
    l.fail(A, t0);
    l.fail(A, t0);
    const Clock::time_point after = t0 + minutes(5);
    EXPECT_EQ(l.lockedFor(A, after), 0);
    EXPECT_EQ(l.fail(A, after), 1);
    EXPECT_EQ(l.fail(A, after + seconds(1)), 0);
    EXPECT_EQ(l.lockedFor(A, after + seconds(1)), 300);
}

TEST(LoginLimiter, AddressesAreCountedSeparately) {
    LoginLimiter l;
    l.fail(A, t0);
    l.fail(A, t0);
    EXPECT_GT(l.lockedFor(A, t0), 0);
    EXPECT_EQ(l.lockedFor(B, t0), 0);
    EXPECT_EQ(l.fail(B, t0), 1);
}

TEST(LoginLimiter, SuccessClearsFailures) {
    LoginLimiter l;
    EXPECT_EQ(l.fail(A, t0), 1);
    l.succeed(A);
    EXPECT_EQ(l.fail(A, t0 + seconds(1)), 1);   // counts from the start again
    EXPECT_EQ(l.lockedFor(A, t0 + seconds(1)), 0);
}

TEST(LoginLimiter, OldFailuresAreForgotten) {
    LoginLimiter l;
    EXPECT_EQ(l.fail(A, t0), 1);
    EXPECT_EQ(l.fail(A, t0 + minutes(5)), 1);   // the first is 5 minutes old: not counted
    EXPECT_EQ(l.lockedFor(A, t0 + minutes(5)), 0);
    EXPECT_EQ(l.fail(A, t0 + minutes(9)), 0);   // two within 5 minutes
    EXPECT_EQ(l.lockedFor(A, t0 + minutes(9)), 300);
}

TEST(LoginLimiter, ManyAddressesStayBounded) {
    LoginLimiter l;
    // A locked-out address survives a flood of single failures from other addresses.
    l.fail(A, t0);
    l.fail(A, t0);
    for (uint32_t i = 0; i < 5000; i++) l.fail(0x0a000000 + i, t0 + seconds(1));
    EXPECT_EQ(l.lockedFor(A, t0 + seconds(1)), 299);
    // Once they are 5 minutes old, they make room again.
    EXPECT_EQ(l.fail(B, t0 + minutes(7)), 1);
    EXPECT_EQ(l.fail(B, t0 + minutes(7)), 0);
    EXPECT_EQ(l.lockedFor(B, t0 + minutes(7)), 300);
}

}  // namespace
