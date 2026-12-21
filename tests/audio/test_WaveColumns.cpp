// SPDX-License-Identifier: GPL-3.0-or-later
//
// The hi-res waveform's columns: the exact lows and highs of each against a
// brute-force pass, a connected line where a column holds less than a frame or
// two, and the reading of a real file, long ones off the caller's thread.
#include <catch2/catch_test_macros.hpp>

#include "audio/sampler/PcWaveColumns.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using crosspad_pc::WaveColumnsState;

namespace {

std::vector<int16_t> noise(uint32_t frames, uint8_t channels) {
    std::vector<int16_t> s(size_t(frames) * channels);
    uint32_t x = 12345;
    for (auto& v : s) {
        x = x * 1103515245u + 12345u;
        v = static_cast<int16_t>(x >> 16);
    }
    return s;
}

crosspad_pc::WaveReader reader_of(const std::vector<int16_t>& s, uint8_t channels) {
    return [&s, channels](uint32_t first, uint32_t frames, int16_t* dst) -> uint32_t {
        const uint32_t total = static_cast<uint32_t>(s.size() / channels);
        if (first >= total) return 0;
        const uint32_t n = std::min(frames, total - first);
        std::memcpy(dst, s.data() + size_t(first) * channels, size_t(n) * channels * sizeof(int16_t));
        return n;
    };
}

void check_exact(const std::vector<int16_t>& s, uint8_t ch, uint32_t start, uint32_t end,
                 uint32_t cols) {
    std::vector<int16_t> lo(cols), hi(cols);
    REQUIRE(crosspad_pc::wave_columns(reader_of(s, ch), ch, start, end, cols, lo.data(), hi.data()));
    const uint64_t n = end - start;
    for (uint32_t i = 0; i < cols; ++i) {
        int mn = INT16_MAX, mx = INT16_MIN;
        for (uint64_t f = start + i * n / cols; f < start + (i + 1) * n / cols; ++f) {
            for (uint8_t c = 0; c < ch; ++c) {
                mn = std::min<int>(mn, s[f * ch + c]);
                mx = std::max<int>(mx, s[f * ch + c]);
            }
        }
        INFO("column " << i << " of " << cols << ", frames " << start << ".." << end);
        REQUIRE(lo[i] == mn);
        REQUIRE(hi[i] == mx);
    }
}

void write_wav(const std::filesystem::path& p, const std::vector<int16_t>& s, uint8_t ch) {
    FILE* f = std::fopen(p.string().c_str(), "wb");
    REQUIRE(f);
    const uint32_t bytes = static_cast<uint32_t>(s.size() * sizeof(int16_t)), riff = 36 + bytes,
                   fmtLen = 16, rate = 44100, byteRate = rate * ch * 2;
    const uint16_t pcm = 1, chans = ch, align = ch * 2, bits = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmtLen, 4, 1, f); std::fwrite(&pcm, 2, 1, f); std::fwrite(&chans, 2, 1, f);
    std::fwrite(&rate, 4, 1, f); std::fwrite(&byteRate, 4, 1, f); std::fwrite(&align, 2, 1, f);
    std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f);
    std::fwrite(s.data(), 1, bytes, f);
    std::fclose(f);
}

WaveColumnsState ask(const std::string& path, uint32_t start, uint32_t end,
                     std::vector<int16_t>& lo, std::vector<int16_t>& hi) {
    return crosspad_pc::wave_columns_of_file(path, start, end, static_cast<uint32_t>(lo.size()),
                                             lo.data(), hi.data());
}

} // namespace

TEST_CASE("Wave columns are the exact low and high of each bin", "[wave]") {
    const auto mono = noise(100000, 1);
    check_exact(mono, 1, 0, 100000, 1163);
    check_exact(mono, 1, 0, 100000, 1);
    check_exact(mono, 1, 37, 99991, 300);
    const auto stereo = noise(40000, 2);
    check_exact(stereo, 2, 0, 40000, 911);     // bins that cross the read chunks
    check_exact(stereo, 2, 5, 5 + 600, 300);   // two frames a column
}

TEST_CASE("Wave columns of less than two frames are one connected line", "[wave]") {
    const std::vector<int16_t> ramp = {0, 1000, 2000, 3000};
    std::vector<int16_t> lo(12), hi(12);
    REQUIRE(crosspad_pc::wave_columns(reader_of(ramp, 1), 1, 0, 4, 12, lo.data(), hi.data()));
    CHECK(lo[0] == 0);
    CHECK(hi[11] == 3000);
    for (int i = 1; i < 12; ++i) CHECK(lo[i] <= hi[i - 1]);

    /* A file of one frame, and a column per frame. */
    const std::vector<int16_t> one = {-5};
    REQUIRE(crosspad_pc::wave_columns(reader_of(one, 1), 1, 0, 1, 12, lo.data(), hi.data()));
    CHECK(lo[11] == -5);
    CHECK(hi[0] == -5);
    CHECK_FALSE(crosspad_pc::wave_columns(reader_of(one, 1), 1, 1, 1, 12, lo.data(), hi.data()));
}

TEST_CASE("Wave columns of a file: its range, its end and a missing one", "[wave]") {
    const auto dir = std::filesystem::temp_directory_path() / "crosspad_wave_columns";
    std::filesystem::create_directories(dir);
    const auto s = noise(3000, 2);
    write_wav(dir / "short.wav", s, 2);
    std::vector<int16_t> lo(100), hi(100), wlo(100), whi(100);

    REQUIRE(ask((dir / "short.wav").string(), 0, 0, lo, hi) == WaveColumnsState::Ok);
    REQUIRE(crosspad_pc::wave_columns(reader_of(s, 2), 2, 0, 3000, 100, wlo.data(), whi.data()));
    CHECK(lo == wlo);
    CHECK(hi == whi);
    /* Past the end is the end; a start past it is the start. */
    REQUIRE(ask((dir / "short.wav").string(), 9999, 123456, lo, hi) == WaveColumnsState::Ok);
    CHECK(lo == wlo);
    CHECK(ask((dir / "none.wav").string(), 0, 0, lo, hi) == WaveColumnsState::Failed);

    /* Too long for the caller's thread: a worker reads it. */
    const auto big = noise(1200000, 2);
    write_wav(dir / "long.wav", big, 2);
    WaveColumnsState st = ask((dir / "long.wav").string(), 0, 0, lo, hi);
    CHECK(st == WaveColumnsState::Pending);
    for (int i = 0; i < 500 && st == WaveColumnsState::Pending; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        st = ask((dir / "long.wav").string(), 0, 0, lo, hi);
    }
    REQUIRE(st == WaveColumnsState::Ok);
    REQUIRE(crosspad_pc::wave_columns(reader_of(big, 2), 2, 0, 1200000, 100, wlo.data(), whi.data()));
    CHECK(lo == wlo);
    CHECK(hi == whi);
    std::filesystem::remove_all(dir);
}
