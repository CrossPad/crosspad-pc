// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

/**
 * A stream another thread may close and reopen while the audio thread is using
 * it. The audio thread passes through without ever waiting; close() shuts the
 * gate and waits for whoever is inside before the buffers are touched.
 */
class RtGate {
public:
    class Pass {
    public:
        explicit Pass(RtGate& g) : gate_(g) {
            gate_.inside_.fetch_add(1);
            open_ = gate_.open_.load();
        }
        ~Pass() { gate_.inside_.fetch_sub(1); }
        Pass(const Pass&) = delete;
        Pass& operator=(const Pass&) = delete;
        explicit operator bool() const { return open_; }

    private:
        RtGate& gate_;
        bool    open_;
    };

    void open() { open_.store(true); }
    void close() {
        open_.store(false);
        while (inside_.load() != 0) std::this_thread::sleep_for(std::chrono::microseconds(100));
    }

private:
    std::atomic<bool> open_{false};
    std::atomic<int>  inside_{0};
};

/// The clock both sides of a resampling ring stamp their calls with.
inline int64_t audioNowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

/**
 * Whether a device stream still runs at its clock: polled now and then with
 * the callback count. A dead device either stops calling, or (ALSA after an
 * unplug) calls in a tight loop.
 */
class StreamWatch {
public:
    void restart() { since_ = 0; }

    bool dead(uint32_t calls, double callsPerSecond, int64_t now = audioNowNs()) {
        if (since_ == 0) { since_ = now; calls_ = calls; return false; }
        const double span = (now - since_) * 1e-9;
        if (span < 1.5) return false;
        const uint32_t seen = calls - calls_;
        since_ = now;
        calls_ = calls;
        return seen == 0 || seen > 4 * callsPerSecond * span + 20;
    }

private:
    int64_t  since_ = 0;
    uint32_t calls_ = 0;
};

/// When to open a died device again: the wait doubles while it keeps dying,
/// up to 64 s, and starts over after two quiet minutes.
struct StreamRetry {
    int64_t at = 0, lastDeath = 0;
    int     deaths = 0;
    void died(int64_t now = audioNowNs()) {
        if (now - lastDeath > 120000000000LL) deaths = 0;
        lastDeath = now;
        ++deaths;
        wait(now);
    }
    void wait(int64_t now = audioNowNs()) {
        at = now + (int64_t(1) << std::min(deaths, 6)) * 1000000000LL;
    }
    bool due(int64_t now = audioNowNs()) const { return now >= at; }
};
