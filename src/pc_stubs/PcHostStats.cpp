// SPDX-License-Identifier: GPL-3.0-or-later
#include "pc_stubs/PcHostStats.hpp"

#include <algorithm>
#include <chrono>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <ctime>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#else
#include <cstdio>
#endif
#endif

namespace {

struct CpuTime {
    uint64_t processUs = 0;   ///< all threads so far
    uint64_t threadUs  = 0;   ///< the calling one
};

CpuTime cpuTime()
{
    CpuTime t;
#if defined(_WIN32)
    FILETIME created, ended, kernel, user;
    const auto us = [](const FILETIME& f) {
        return (((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 10;
    };
    if (GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) t.processUs = us(kernel) + us(user);
    if (GetThreadTimes(GetCurrentThread(), &created, &ended, &kernel, &user)) t.threadUs = us(kernel) + us(user);
#else
    const auto us = [](clockid_t clock) {
        timespec ts{};
        if (clock_gettime(clock, &ts) != 0) return (uint64_t)0;
        return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
    };
    t.processUs = us(CLOCK_PROCESS_CPUTIME_ID);
    t.threadUs = us(CLOCK_THREAD_CPUTIME_ID);
#endif
    return t;
}

void readMemory(uint64_t& free, uint64_t& total)
{
#if defined(_WIN32)
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    if (!GlobalMemoryStatusEx(&m)) return;
    free = m.ullAvailPhys;
    total = m.ullTotalPhys;
#elif defined(__APPLE__)
    size_t n = sizeof total;
    if (sysctlbyname("hw.memsize", &total, &n, nullptr, 0) != 0) return;
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vm, &count) != KERN_SUCCESS) return;
    free = ((uint64_t)vm.free_count + vm.inactive_count) * (uint64_t)vm_kernel_page_size;
#else
    std::FILE* f = std::fopen("/proc/meminfo", "r");
    if (!f) return;
    char line[128];
    unsigned long long kb = 0;
    while (std::fgets(line, sizeof line, f)) {
        if (std::sscanf(line, "MemTotal: %llu", &kb) == 1) total = kb * 1024;
        else if (std::sscanf(line, "MemAvailable: %llu", &kb) == 1) { free = kb * 1024; break; }
    }
    std::fclose(f);
#endif
}

} // namespace

PcHostStats pc_host_stats()
{
    using clock = std::chrono::steady_clock;
    static PcHostStats last;
    static clock::time_point at;
    static CpuTime before;

    const auto now = clock::now();
    const bool first = at == clock::time_point{};
    const auto us = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(now - at).count();
    if (!first && us < 450000) return last;

    const CpuTime cpu = cpuTime();
    if (!first) {
        const uint64_t ui = cpu.threadUs - std::min(cpu.threadUs, before.threadUs);
        const uint64_t all = cpu.processUs - std::min(cpu.processUs, before.processUs);
        const auto pct = [us](uint64_t busy) { return (uint32_t)((busy * 100 + us / 2) / us); };
        last.uiCpuPct = pct(ui);
        last.restCpuPct = pct(all - std::min(all, ui));
    }
    readMemory(last.ramFree, last.ramTotal);
    at = now;
    before = cpu;
    return last;
}
