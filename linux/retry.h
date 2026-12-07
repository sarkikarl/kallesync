#pragma once
// Retries something for a while: used for the screen size (TODO 012), which kmscap can be
// without for a moment (monitor off, GDM autologin still setting the mode).

#include <algorithm>
#include <chrono>
#include <thread>

enum class RetryResult { Ok, TimedOut, Stopped };

// Calls attempt() until it returns true, for at most `limit`, waiting `interval` between
// calls; the last call is made when `limit` runs out. Returns Stopped as soon as keepGoing()
// returns false, which it checks at least every 100 ms while waiting. waiting(timeLeft) is
// called after the first failed attempt, then about every `report`.
template <class Attempt, class KeepGoing, class Waiting>
RetryResult retryFor(std::chrono::milliseconds limit, std::chrono::milliseconds interval,
                     std::chrono::milliseconds report, Attempt attempt, KeepGoing keepGoing,
                     Waiting waiting) {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point end = Clock::now() + limit;
    Clock::time_point nextReport = Clock::now();
    for (;;) {
        if (attempt()) return RetryResult::Ok;
        Clock::time_point now = Clock::now();
        if (now >= end) return RetryResult::TimedOut;
        if (now >= nextReport) {
            waiting(std::chrono::duration_cast<std::chrono::milliseconds>(end - now));
            nextReport = now + report;
        }
        const Clock::time_point wake = std::min(now + interval, end);
        while ((now = Clock::now()) < wake) {
            if (!keepGoing()) return RetryResult::Stopped;
            std::this_thread::sleep_for(
                std::min<Clock::duration>(wake - now, std::chrono::milliseconds(100)));
        }
        if (!keepGoing()) return RetryResult::Stopped;
    }
}
