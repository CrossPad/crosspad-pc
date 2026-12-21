// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

/// What this process takes of the computer.
struct PcHostStats {
    uint32_t cpuPct = 0;   ///< processor time over the last second, 100 = one core busy
    uint32_t ramMb  = 0;   ///< resident memory
};

/// The figures, measured again at most once a second. One thread's (LVGL's).
PcHostStats pc_host_stats();
