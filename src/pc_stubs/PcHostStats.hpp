// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

/// What the simulator takes of the computer's processor, 100 = one core busy,
/// and what the computer has left of its memory.
struct PcHostStats {
    uint32_t uiCpuPct   = 0;   ///< the calling (LVGL's) thread
    uint32_t restCpuPct = 0;   ///< every other thread of the process
    uint64_t ramFree    = 0;   ///< bytes a program could still take
    uint64_t ramTotal   = 0;
};

/// The figures, measured again at most twice a second. LVGL's thread only: it
/// is the one told apart.
PcHostStats pc_host_stats();
