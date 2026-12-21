// SPDX-License-Identifier: GPL-3.0-or-later
//
// The ring between two clocks: simulated devices, no real time. The writer and
// the reader each have a block size, a rate and a crystal error; their calls are
// played in time order. What comes out is judged by fitting a sine to it.

#include <catch2/catch_test_macros.hpp>

#include <crosspad/audio/AsyncResampler.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using crosspad::AsyncResampler;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kAmp = 0.5;

/// Fits a*sin(wi) + b*cos(wi) + c to @p n left-channel samples, refining w
/// from @p freq (cycles per sample) by Gauss-Newton; returns the residual's RMS.
/// A gap or a jump of one sample in the window is far above the noise floor.
double fitSine(const float* x, size_t n, double& freq, double& amp) {
    double w = 2 * kPi * freq, a = 0, b = 0, c = 0, res = 0;
    for (int pass = 0; pass < 4; ++pass) {
        const int dim = pass == 0 ? 3 : 4;   // the first pass has no amplitude yet
        double m[4][5] = {};
        const double cw = std::cos(w), sw = std::sin(w);
        double si = 0, co = 1;
        for (size_t i = 0; i < n; ++i) {
            const double v[5] = {si, co, 1.0, (a * co - b * si) * (static_cast<double>(i) / n),
                                 x[2 * i]};
            for (int r = 0; r < dim; ++r) {
                for (int k = r; k < dim; ++k) m[r][k] += v[r] * v[k];
                m[r][4] += v[r] * v[4];
            }
            const double t = si * cw + co * sw;
            co = co * cw - si * sw;
            si = t;
        }
        for (int r = 0; r < dim; ++r)
            for (int k = 0; k < r; ++k) m[r][k] = m[k][r];
        for (int k = 0; k < dim; ++k)
            for (int r = 0; r < dim; ++r) {
                if (r == k) continue;
                const double f = m[r][k] / m[k][k];
                for (int q = k; q < dim; ++q) m[r][q] -= f * m[k][q];
                m[r][4] -= f * m[k][4];
            }
        a = m[0][4] / m[0][0];
        b = m[1][4] / m[1][1];
        c = m[2][4] / m[2][2];
        if (dim == 4) w += m[3][4] / m[3][3] / n;
    }
    const double cw = std::cos(w), sw = std::sin(w);
    double si = 0, co = 1;
    for (size_t i = 0; i < n; ++i) {
        const double e = x[2 * i] - a * si - b * co - c;
        res += e * e;
        const double t = si * cw + co * sw;
        co = co * cw - si * sw;
        si = t;
    }
    freq = w / (2 * kPi);
    amp = std::sqrt(a * a + b * b);
    return std::sqrt(res / n);
}

struct Run {
    uint32_t inRate = 48000, outRate = 48000, inBlock = 256, outBlock = 256;
    double inPpm = 0, outPpm = 0;
    double seconds = 120, tone = 997;
    double jitterMs = 0;      ///< each writer wakeup late by 0..this
    uint32_t burst = 1;       ///< reads made back to back, then a long wait
};

struct Result {
    AsyncResampler::Stats settled, end;  ///< after 5 s, and at the end
    double worstResidualDb = -999, worstFreqErrPpm = 0, worstAmpErrDb = 0;
    float latencyMs = 0;
};

Result run(const Run& r) {
    AsyncResampler rs;
    rs.configure({r.inRate, r.outRate, r.inBlock, r.outBlock, false});

    const double inHz = r.inRate * (1 + r.inPpm * 1e-6);
    const double outHz = r.outRate * (1 + r.outPpm * 1e-6);
    std::vector<float> in(r.inBlock * 2), out(r.outBlock * 2), kept;
    uint64_t wrote = 0, readBlocks = 0, writeBlocks = 0;
    uint32_t seed = 1;
    double lateness = 0;
    Result res;
    bool marked = false;
    // The tone's frequency in the reader's samples: a signal of `tone` Hz on
    // the writer's nominal clock, played at its real rate, sampled by the reader.
    const double expect = r.tone / r.inRate * inHz / outHz;

    for (;;) {
        const double tw = writeBlocks * r.inBlock / inHz + lateness;
        const double tr = 0.0013 + (readBlocks / r.burst * r.burst) * r.outBlock / outHz
                          + (readBlocks % r.burst) * 20e-6;
        if (std::min(tw, tr) > r.seconds) break;
        if (tw <= tr) {
            for (uint32_t i = 0; i < r.inBlock; ++i, ++wrote)
                in[2 * i] = in[2 * i + 1] =
                    static_cast<float>(kAmp * std::sin(2 * kPi * r.tone * wrote / r.inRate));
            rs.write(in.data(), r.inBlock, static_cast<int64_t>(tw * 1e9) + 1);
            ++writeBlocks;
            seed = seed * 1103515245u + 12345u;
            lateness = r.jitterMs * 1e-3 * ((seed >> 16) & 1023) / 1023.0;
        } else {
            rs.read(out.data(), r.outBlock, static_cast<int64_t>(tr * 1e9) + 1);
            ++readBlocks;
            if (tr > 5 && !marked) { res.settled = rs.stats(); marked = true; }
            if (tr > 5) kept.insert(kept.end(), out.begin(), out.end());
        }
    }
    res.end = rs.stats();
    res.latencyMs = rs.latencyMs();

    constexpr size_t kWin = 2048;
    double freqSum = 0;
    size_t windows = 0;
    for (size_t at = 0; at + kWin <= kept.size() / 2; at += kWin) {
        double f = expect, amp = 0;
        const double resid = fitSine(&kept[at * 2], kWin, f, amp);
        freqSum += f;
        ++windows;
        res.worstResidualDb = std::max(res.worstResidualDb,
                                       20 * std::log10(resid / (kAmp / std::sqrt(2.0)) + 1e-12));
        res.worstAmpErrDb = std::max(res.worstAmpErrDb, std::fabs(20 * std::log10(amp / kAmp + 1e-12)));
    }
    res.worstFreqErrPpm = std::fabs(freqSum / windows / expect - 1) * 1e6;
    return res;
}

/// @p residualDb: a writer late by a jittering amount wobbles the ratio a
/// little, which a fit at one frequency reads as residual.
void check(const Run& r, double residualDb = -70) {
    const Result res = run(r);
    std::printf("  %5u->%5u blk %4u/%4u ppm %+4.0f/%+4.0f jit %4.1f: underruns %u short %llu "
                "dropped %llu resync %u | residual %.1f dB, freq %.2f ppm, amp %.3f dB, latency %.1f ms\n",
                r.inRate, r.outRate, r.inBlock, r.outBlock, r.inPpm, r.outPpm, r.jitterMs,
                res.end.underruns - res.settled.underruns,
                (unsigned long long)(res.end.shortFrames - res.settled.shortFrames),
                (unsigned long long)res.end.droppedFrames, res.end.resyncs,
                res.worstResidualDb, res.worstFreqErrPpm, res.worstAmpErrDb, res.latencyMs);
    CHECK(res.end.underruns == res.settled.underruns);
    CHECK(res.end.shortFrames == res.settled.shortFrames);
    CHECK(res.end.droppedFrames == 0);
    CHECK(res.end.resyncs == 0);
    CHECK(res.worstResidualDb < residualDb);
    CHECK(res.worstFreqErrPpm < 20);
    CHECK(res.worstAmpErrDb < 0.05);
}

const uint32_t kRates[] = {44100, 48000, 96000};

} // namespace

TEST_CASE("AsyncResampler: every rate pair under 200 ppm of drift", "[audio][resampler]") {
    for (uint32_t in : kRates)
        for (uint32_t out : kRates)
            for (double ppm : {200.0, -200.0}) {
                Run r;
                r.inRate = in;
                r.outRate = out;
                r.outBlock = out == 96000 ? 512 : 256;
                r.inPpm = -ppm / 2;
                r.outPpm = ppm / 2;
                r.seconds = 30;
                check(r);
            }
}

TEST_CASE("AsyncResampler: minutes of drift with nearly equal block periods", "[audio][resampler]") {
    Run r;
    r.outPpm = 200;
    r.seconds = 180;
    check(r);
    r.outPpm = -200;
    check(r);
}

TEST_CASE("AsyncResampler: a late writer and large reader blocks", "[audio][resampler]") {
    Run r;
    r.inRate = 44100;
    r.outBlock = 2048;          // a sound server's large quantum
    r.outPpm = 100;
    r.seconds = 30;
    check(r);
    r.outBlock = 256;
    r.jitterMs = 2;
    check(r, -55);
}

TEST_CASE("AsyncResampler: down-conversion rejects what would alias", "[audio][resampler]") {
    AsyncResampler rs;
    rs.configure({96000, 48000, 256, 256, false});
    std::vector<float> in(512), out(512);
    double peak = 0;
    for (int b = 0; b < 400; ++b) {
        for (int i = 0; i < 256; ++i)   // 30 kHz: would fold to 18 kHz at 48 k
            in[2 * i] = in[2 * i + 1] = static_cast<float>(0.5 * std::sin(2 * kPi * 30000 * (b * 256 + i) / 96000.0));
        rs.write(in.data(), 256, static_cast<int64_t>(b * 256 / 96000.0 * 1e9) + 1);
        if (b % 2 == 0) continue;
        rs.write(in.data(), 0, static_cast<int64_t>(b * 256 / 96000.0 * 1e9) + 1);
        rs.read(out.data(), 256, static_cast<int64_t>(b * 256 / 96000.0 * 1e9) + 2);
        if (b > 100)
            for (float v : out) peak = std::max(peak, static_cast<double>(std::fabs(v)));
    }
    CHECK(20 * std::log10(peak / 0.5 + 1e-12) < -70);
}

TEST_CASE("AsyncResampler: a stopped writer, then a resumed one", "[audio][resampler]") {
    AsyncResampler rs;
    rs.configure({48000, 48000, 256, 256, false, true});
    std::vector<int16_t> in(512, 1000), out(512);
    auto t = [](int b) { return static_cast<int64_t>(b * 256 / 48000.0 * 1e9) + 1; };
    for (int b = 0; b < 100; ++b) { rs.write(in.data(), 256, t(b)); rs.read(out.data(), 256, t(b)); }
    CHECK(out[0] == 1000);
    const float target = rs.stats().targetFrames;
    for (int b = 100; b < 600; ++b) rs.read(out.data(), 256, t(b));
    CHECK(out[0] == 0);
    CHECK(rs.stats().underruns == 0);
    for (int b = 600; b < 700; ++b) { rs.write(in.data(), 256, t(b)); rs.read(out.data(), 256, t(b)); }
    CHECK(out[0] == 1000);
    CHECK(rs.stats().underruns == 0);
    // A stop is not jitter: the latency is what it was.
    CHECK(rs.stats().targetFrames < target + 8);
}

TEST_CASE("AsyncResampler: a writer that is late counts, and gets more room", "[audio][resampler]") {
    AsyncResampler rs;
    rs.configure({48000, 48000, 256, 256, false, true});
    std::vector<int16_t> in(512, 1000), out(512);
    auto t = [](int b) { return static_cast<int64_t>(b * 256 / 48000.0 * 1e9) + 1; };
    for (int b = 0; b < 100; ++b) { rs.write(in.data(), 256, t(b)); rs.read(out.data(), 256, t(b)); }
    const float target = rs.stats().targetFrames;
    for (int b = 100; b < 108; ++b) rs.read(out.data(), 256, t(b));   // 40 ms of nothing
    for (int b = 108; b < 200; ++b) { rs.write(in.data(), 256, t(b)); rs.read(out.data(), 256, t(b)); }
    CHECK(rs.stats().underruns == 1);
    CHECK(rs.stats().shortFrames > 0);
    CHECK(rs.stats().targetFrames > target);
}

TEST_CASE("AsyncResampler: a stalled reader throws the backlog away", "[audio][resampler]") {
    AsyncResampler rs;
    rs.configure({48000, 48000, 256, 256, false});
    std::vector<int16_t> in(512, 1), out(512);
    auto t = [](int b) { return static_cast<int64_t>(b * 256 / 48000.0 * 1e9) + 1; };
    for (int b = 0; b < 50; ++b) { rs.write(in.data(), 256, t(b)); rs.read(out.data(), 256, t(b)); }
    for (int b = 50; b < 400; ++b) rs.write(in.data(), 256, t(b));
    CHECK(rs.stats().droppedFrames > 0);
    rs.read(out.data(), 256, t(400));
    CHECK(rs.stats().resyncs == 1);
    CHECK(rs.latencyMs() < 30);
}

TEST_CASE("AsyncResampler: one clock and one rate passes samples through", "[audio][resampler]") {
    AsyncResampler rs;
    rs.configure({48000, 48000, 256, 256, true});
    REQUIRE(rs.passthrough());
    std::vector<int16_t> in(512), out(512);
    for (int i = 0; i < 512; ++i) in[i] = static_cast<int16_t>(i * 131 - 32768);
    rs.write(in.data(), 256, 1);
    CHECK(rs.read(out.data(), 256, 1) == 256);
    CHECK(out == in);
}

TEST_CASE("AsyncResampler: a reader that pulls in bursts", "[audio][resampler]") {
    Run r;
    r.inRate = 44100;
    r.inBlock = 128;
    r.burst = 4;               // a sound server asking for four blocks at a time
    r.outPpm = 100;
    r.seconds = 40;
    check(r, -70);
    r.outRate = 96000;
    r.outPpm = -100;
    r.burst = 8;
    check(r, -70);
}
