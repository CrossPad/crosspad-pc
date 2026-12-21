// SPDX-License-Identifier: GPL-3.0-or-later

#include "PcWaveColumns.hpp"
#include "PcKitLoad.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <list>
#include <mutex>
#include <thread>
#include <vector>

namespace crosspad_pc {
namespace {

constexpr uint32_t kChunkFrames = 16384;
/// Ranges up to this many samples are read on the caller's thread: a few
/// milliseconds from the page cache.
constexpr uint64_t kInlineSamples = 1u << 20;
/// Pictures kept: every layer of a few kits, a few kB each.
constexpr size_t kKept = 192;
constexpr size_t kQueued = 16;

struct Key {
    std::string path;
    int64_t     size = 0, mtime = 0;
    uint32_t    start = 0, end = 0, cols = 0;
    bool operator==(const Key& o) const {
        return start == o.start && end == o.end && cols == o.cols && size == o.size &&
               mtime == o.mtime && path == o.path;
    }
};

struct Picture {
    Key                  key;
    bool                 ok = false;
    std::vector<int16_t> lo, hi;
};

struct Job {
    Key                             key;                 // the range as asked
    uint32_t                        start = 0, end = 0;  // and within the file
    kit_load::PcSampleSource::Entry entry;
};

/* Never destroyed: the worker still waits on them while the program ends. */
std::mutex&              s_mu   = *new std::mutex;
std::condition_variable& s_wake = *new std::condition_variable;
std::list<Picture>&      s_kept = *new std::list<Picture>;   // most recently used first
std::deque<Job>&         s_jobs = *new std::deque<Job>;      // newest first
Key&                     s_working = *new Key;

Picture read_picture(const Job& j) {
    Picture p;
    p.key = j.key;
    p.lo.resize(j.key.cols);
    p.hi.resize(j.key.cols);
    FILE* f = std::fopen(j.key.path.c_str(), "rb");
    if (!f) return p;
    const uint32_t frameBytes = j.entry.channels * sizeof(int16_t);
    const WaveReader read = [&](uint32_t first, uint32_t frames, int16_t* dst) -> uint32_t {
        if (std::fseek(f, static_cast<long>(j.entry.dataOffset + uint64_t(first) * frameBytes),
                       SEEK_SET) != 0) return 0;
        return static_cast<uint32_t>(std::fread(dst, frameBytes, frames, f));
    };
    p.ok = wave_columns(read, j.entry.channels, j.start, j.end, j.key.cols,
                        p.lo.data(), p.hi.data());
    std::fclose(f);
    return p;
}

/// s_mu held.
void keep(Picture&& p) {
    s_kept.push_front(std::move(p));
    while (s_kept.size() > kKept) s_kept.pop_back();
}

#ifndef __EMSCRIPTEN__
void worker() {
    std::unique_lock<std::mutex> lk(s_mu);
    for (;;) {
        s_wake.wait(lk, [] { return !s_jobs.empty(); });
        const Job job = std::move(s_jobs.front());
        s_jobs.pop_front();
        s_working = job.key;
        lk.unlock();
        Picture p = read_picture(job);
        lk.lock();
        s_working = Key{};
        keep(std::move(p));
    }
}
#endif

} // namespace

bool wave_columns(const WaveReader& read, uint8_t channels, uint32_t start, uint32_t end,
                  uint32_t cols, int16_t* lo, int16_t* hi) {
    if (!channels || !cols || end <= start || !lo || !hi) return false;
    const uint32_t n = end - start;

    if (n < 2ull * cols) {
        std::vector<int16_t> s(static_cast<size_t>(n) * channels);
        const uint32_t got = read(start, n, s.data());
        if (!got) return false;
        for (uint32_t i = 0; i < cols; ++i) {
            lo[i] = INT16_MAX;
            hi[i] = INT16_MIN;
        }
        for (uint8_t c = 0; c < channels; ++c) {
            /* The line through the samples at position t, in frames. */
            auto at = [&](double t) {
                const uint32_t k = std::min(static_cast<uint32_t>(t), got - 1);
                const uint32_t k1 = std::min(k + 1, got - 1);
                const double a = s[size_t(k) * channels + c], b = s[size_t(k1) * channels + c];
                return static_cast<int16_t>(std::lround(a + (b - a) * std::min(1.0, t - k)));
            };
            for (uint32_t i = 0; i < cols; ++i) {
                const double t0 = double(i) * n / cols, t1 = double(i + 1) * n / cols;
                const int16_t v0 = at(t0), v1 = at(t1);
                int16_t mn = std::min(v0, v1), mx = std::max(v0, v1);
                for (uint32_t k = static_cast<uint32_t>(std::ceil(t0)); k < got && k <= t1; ++k) {
                    mn = std::min(mn, s[size_t(k) * channels + c]);
                    mx = std::max(mx, s[size_t(k) * channels + c]);
                }
                lo[i] = std::min(lo[i], mn);
                hi[i] = std::max(hi[i], mx);
            }
        }
        return true;
    }

    std::vector<int16_t> buf(static_cast<size_t>(kChunkFrames) * channels);
    uint32_t col = 0;
    uint32_t next = static_cast<uint32_t>(uint64_t(n) / cols);   // first frame of column col + 1
    int mn = INT16_MAX, mx = INT16_MIN;
    bool any = false;
    for (uint32_t done = 0; done < n;) {
        const uint32_t got = read(start + done, std::min(kChunkFrames, n - done), buf.data());
        if (!got) break;
        any = true;
        for (uint32_t k = 0; k < got;) {
            const uint32_t run = std::min(got - k, next - (done + k));
            const int16_t* p = buf.data() + size_t(k) * channels;
            for (size_t x = 0, m = size_t(run) * channels; x < m; ++x) {
                mn = std::min<int>(mn, p[x]);
                mx = std::max<int>(mx, p[x]);
            }
            k += run;
            if (done + k == next) {
                lo[col] = static_cast<int16_t>(mn);
                hi[col] = static_cast<int16_t>(mx);
                mn = INT16_MAX;
                mx = INT16_MIN;
                ++col;
                next = static_cast<uint32_t>(uint64_t(col + 1) * n / cols);
            }
        }
        done += got;
    }
    /* A file shorter than its header says: silence for what is not there. */
    for (; col < cols; ++col) {
        lo[col] = static_cast<int16_t>(mn <= mx ? mn : 0);
        hi[col] = static_cast<int16_t>(mn <= mx ? mx : 0);
        mn = INT16_MAX;
        mx = INT16_MIN;
    }
    return any;
}

WaveColumnsState wave_columns_of_file(const std::string& path, uint32_t start, uint32_t end,
                                      uint32_t cols, int16_t* lo, int16_t* hi) {
    if (path.empty() || !cols || !lo || !hi) return WaveColumnsState::Failed;
    /* Finer than stat()'s seconds: a job can write a file twice within one. */
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) return WaveColumnsState::Failed;
    const auto written = std::filesystem::last_write_time(path, ec);
    if (ec) return WaveColumnsState::Failed;
    Job job;
    job.key = Key{path, static_cast<int64_t>(size),
                  static_cast<int64_t>(written.time_since_epoch().count()), start, end, cols};

    auto give = [&](const Picture& p) {
        if (!p.ok) return WaveColumnsState::Failed;
        std::memcpy(lo, p.lo.data(), cols * sizeof(int16_t));
        std::memcpy(hi, p.hi.data(), cols * sizeof(int16_t));
        return WaveColumnsState::Ok;
    };

    std::unique_lock<std::mutex> lk(s_mu);
    for (auto it = s_kept.begin(); it != s_kept.end(); ++it) {
        if (it->key == job.key) {
            s_kept.splice(s_kept.begin(), s_kept, it);
            return give(s_kept.front());
        }
    }
    if (s_working == job.key) return WaveColumnsState::Pending;
    for (const Job& j : s_jobs) if (j.key == job.key) return WaveColumnsState::Pending;
    lk.unlock();

    if (!kit_load::PcSampleSource::parse(path.c_str(), job.entry)) return WaveColumnsState::Failed;
    job.end = !end || end > job.entry.frames ? job.entry.frames : end;
    job.start = start < job.end ? start : 0;
    const uint64_t samples = uint64_t(job.end - job.start) * job.entry.channels;

#ifndef __EMSCRIPTEN__
    if (samples > kInlineSamples) {
        static std::once_flag once;
        std::call_once(once, [] { std::thread(worker).detach(); });
        lk.lock();
        s_jobs.push_front(std::move(job));
        if (s_jobs.size() > kQueued) s_jobs.pop_back();
        s_wake.notify_one();
        return WaveColumnsState::Pending;
    }
#endif
    Picture p = read_picture(job);
    lk.lock();
    keep(std::move(p));
    return give(s_kept.front());
}

} // namespace crosspad_pc
