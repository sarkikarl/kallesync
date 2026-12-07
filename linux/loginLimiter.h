#pragma once
// Failed logins per IPv4 address (TODO 015). MAX_FAILURES failed logins from an address
// within LOCKOUT lock it out for LOCKOUT, counted from the failure that locked it. A
// successful login clears its count; failures older than LOCKOUT are forgotten.
//
// A failure is a login that got as far as a password check and failed it: a wrong KalleSync
// password, or a Linux username and password PAM refused. Packets that never reach a check
// (junk, an answer to a challenge the sender never got) don't count, so someone who forges
// the viewer's address can't lock it out.
//
// Kept in memory only: restarting the backend forgets every lockout.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

class LoginLimiter {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr int                  MAX_FAILURES  = 2;
    static constexpr std::chrono::seconds LOCKOUT{5 * 60};
    static constexpr size_t               MAX_ADDRESSES = 1024;   // bounds the memory used

    // Seconds left in addr's lockout, rounded up; 0 if addr may try to log in.
    int lockedFor(uint32_t addr, Clock::time_point now) const {
        for (const Entry& e : entries_)
            if (e.addr == addr && e.lockedUntil > now)
                return int(std::chrono::ceil<std::chrono::seconds>(e.lockedUntil - now).count());
        return 0;
    }

    // Records a failed login from addr. Returns how many attempts it has left; 0 means it is
    // locked out now, for LOCKOUT.
    int fail(uint32_t addr, Clock::time_point now) {
        Entry* e = find(addr);
        if (!e) e = add(addr, now);
        if (e->failures > 0 && now - e->firstFailure >= LOCKOUT) e->failures = 0;
        if (e->failures == 0) e->firstFailure = now;
        e->lastFailure = now;
        if (++e->failures < MAX_FAILURES) return MAX_FAILURES - e->failures;
        e->failures = 0;   // after the lockout, it starts over
        e->lockedUntil = now + LOCKOUT;
        return 0;
    }

    // addr logged in: forget its failures.
    void succeed(uint32_t addr) {
        for (size_t i = 0; i < entries_.size(); i++) {
            if (entries_[i].addr == addr) {
                entries_[i] = entries_.back();
                entries_.pop_back();
                return;
            }
        }
    }

private:
    struct Entry {
        uint32_t          addr;
        int               failures;
        Clock::time_point firstFailure;   // first of the failures counted now
        Clock::time_point lastFailure;
        Clock::time_point lockedUntil;    // in the past when not locked out
    };

    Entry* find(uint32_t addr) {
        for (Entry& e : entries_)
            if (e.addr == addr) return &e;
        return nullptr;
    }

    Entry* add(uint32_t addr, Clock::time_point now) {
        if (entries_.size() >= MAX_ADDRESSES) {
            // Drop what no longer matters: not locked out, and no failure in the window.
            std::vector<Entry> keep;
            for (const Entry& e : entries_)
                if (e.lockedUntil > now || (e.failures > 0 && now - e.firstFailure < LOCKOUT))
                    keep.push_back(e);
            entries_.swap(keep);
        }
        if (entries_.size() >= MAX_ADDRESSES) {
            // Still full. Drop the address not locked out that failed longest ago, so a flood
            // of failures from other addresses can't end a lockout early. If every one is
            // locked out, drop the lockout that ends first.
            size_t drop = entries_.size();
            for (size_t i = 0; i < entries_.size(); i++)
                if (entries_[i].lockedUntil <= now &&
                    (drop == entries_.size() || entries_[i].lastFailure < entries_[drop].lastFailure))
                    drop = i;
            if (drop == entries_.size()) {
                drop = 0;
                for (size_t i = 1; i < entries_.size(); i++)
                    if (entries_[i].lockedUntil < entries_[drop].lockedUntil) drop = i;
            }
            entries_[drop] = entries_.back();
            entries_.pop_back();
        }
        entries_.push_back(Entry{addr, 0, now, now, Clock::time_point{}});
        return &entries_.back();
    }

    std::vector<Entry> entries_;
};
