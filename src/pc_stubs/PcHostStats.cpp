// SPDX-License-Identifier: GPL-3.0-or-later
#include "pc_stubs/PcHostStats.hpp"

#include <chrono>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#else
#include <cstdio>
#include <unistd.h>
#endif
#endif

namespace {

/// Processor time of all threads so far, in microseconds.
uint64_t cpuTimeUs()
{
#if defined(_WIN32)
    FILETIME created, ended, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) return 0;
    const auto us = [](const FILETIME& t) {
        return (((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime) / 10;
    };
    return us(kernel) + us(user);
#else
    rusage r{};
    if (getrusage(RUSAGE_SELF, &r) != 0) return 0;
    const auto us = [](const timeval& t) { return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_usec; };
    return us(r.ru_utime) + us(r.ru_stime);
#endif
}

uint64_t residentBytes()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS m{};
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m)) return 0;
    return m.WorkingSetSize;
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &n) != KERN_SUCCESS) return 0;
    return info.resident_size;
#else
    unsigned long total = 0, resident = 0;
    if (std::FILE* f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%lu %lu", &total, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return (uint64_t)resident * (uint64_t)sysconf(_SC_PAGESIZE);
#endif
}

} // namespace

PcHostStats pc_host_stats()
{
    using clock = std::chrono::steady_clock;
    static PcHostStats last;
    static clock::time_point at;
    static uint64_t cpuAt = 0;

    const auto now = clock::now();
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - at).count();
    if (at != clock::time_point{} && us < 1000000) return last;

    const uint64_t cpu = cpuTimeUs();
    if (at != clock::time_point{} && cpu >= cpuAt)
        last.cpuPct = (uint32_t)(((cpu - cpuAt) * 100 + (uint64_t)us / 2) / (uint64_t)us);
    last.ramMb = (uint32_t)(residentBytes() / (1024 * 1024));
    at = now;
    cpuAt = cpu;
    return last;
}
