// SPDX-License-Identifier: GPL-3.0-or-later
//
// A device that went away, faked by its callback count: no device is opened.

#include <catch2/catch_test_macros.hpp>

#include "audio/RtGate.hpp"

namespace {
constexpr int64_t kSec = 1000000000;
constexpr double kRate = 187.5;   // 256 frames at 48 k
}

TEST_CASE("StreamWatch: a stream served at its clock is alive", "[audio][stream-watch]") {
    StreamWatch w;
    for (int t = 0; t < 20; t += 2)
        CHECK_FALSE(w.dead(static_cast<uint32_t>(t * kRate), kRate, (t + 1) * kSec));
}

TEST_CASE("StreamWatch: a stream no longer served, or spinning, is dead", "[audio][stream-watch]") {
    StreamWatch stopped;
    CHECK_FALSE(stopped.dead(100, kRate, kSec));
    CHECK(stopped.dead(100, kRate, 3 * kSec));

    // ALSA after an unplug: every write fails at once ("Input/output error")
    // and the callback comes back in a tight loop.
    StreamWatch spinning;
    CHECK_FALSE(spinning.dead(100, kRate, kSec));
    CHECK(spinning.dead(100 + 400000, kRate, 3 * kSec));

    // Too soon to judge: the answer waits for a longer span.
    StreamWatch early;
    CHECK_FALSE(early.dead(100, kRate, kSec));
    CHECK_FALSE(early.dead(100, kRate, 2 * kSec));
    CHECK(early.dead(100, kRate, 3 * kSec));
}

TEST_CASE("StreamRetry: the wait doubles while the device keeps dying", "[audio][stream-watch]") {
    StreamRetry r;
    r.died(1000 * kSec);
    CHECK_FALSE(r.due(1001 * kSec));
    CHECK(r.due(1002 * kSec));
    r.died(1002 * kSec);
    CHECK_FALSE(r.due(1005 * kSec));
    CHECK(r.due(1006 * kSec));
    r.died(2000 * kSec);   // long quiet: from the start
    CHECK(r.due(2002 * kSec));
}
