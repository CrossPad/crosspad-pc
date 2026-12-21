// SPDX-License-Identifier: GPL-3.0-or-later
#include "pc_stubs/PcPower.hpp"

#include "crosspad/status/CrosspadStatus.hpp"

#include <SDL2/SDL_power.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

extern crosspad::CrosspadStatus status;

namespace {

constexpr auto kPollPeriod = std::chrono::seconds(5);
constexpr int kLowPct = 15;

/* One word, so the GUI never reads half a reading: the percentage in the low
 * byte, the two flags above it. */
std::atomic<unsigned> s_reading{100};

void publish(const PcPowerReading& r)
{
    s_reading = (unsigned)r.pct | (r.noBattery ? 0x100u : 0u) | (r.onMains ? 0x200u : 0u);
    status.batteryPct = r.noBattery ? (int8_t)-1 : (int8_t)r.pct;
    status.batteryLow = !r.noBattery && !r.onMains && r.pct < kLowPct;
    status.stm32.chargingStatus = r.onMains;
}

PcPowerReading readHost()
{
    PcPowerReading r;
    int pct = -1;
    const SDL_PowerState st = SDL_GetPowerInfo(nullptr, &pct);
    /* Unknown (no interface to ask) is a desktop as far as the simulator can
     * tell. */
    r.noBattery = st == SDL_POWERSTATE_NO_BATTERY || st == SDL_POWERSTATE_UNKNOWN;
    r.onMains = st == SDL_POWERSTATE_CHARGING || st == SDL_POWERSTATE_CHARGED;
    /* Some batteries report a state and no percentage. */
    r.pct = pct < 0 ? 100 : pct > 100 ? 100 : pct;
    return r;
}

} // namespace

bool pc_power_parse(const char* text, PcPowerReading& out)
{
    if (!text || !*text) return false;
    PcPowerReading r;
    if ((text[0] == 'a' || text[0] == 'A') && (text[1] == 'c' || text[1] == 'C') && !text[2]) {
        r.noBattery = true;
    } else {
        char* end = nullptr;
        const long v = std::strtol(text, &end, 10);
        if (end == text || v < 0 || v > 100) return false;
        if (*end == '+') { r.onMains = true; end++; }
        if (*end) return false;
        r.pct = (int)v;
    }
    out = r;
    return true;
}

void pc_power_start()
{
    const char* fake = std::getenv("CROSSPAD_FAKE_BATTERY");
    PcPowerReading r;
    if (pc_power_parse(fake, r)) {
        publish(r);
        return;
    }
    if (fake && *fake) {
        std::printf("[Power] CROSSPAD_FAKE_BATTERY=%s is not ac, <pct> or <pct>+; ignored\n", fake);
    }
    publish(readHost());
    /* Off the LVGL thread: the reading is a D-Bus round trip or a walk of
     * sysfs. Runs until the process ends, touching only statics. */
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(kPollPeriod);
            publish(readHost());
        }
    }).detach();
}

PcPowerReading pc_power_source()
{
    const unsigned v = s_reading;
    PcPowerReading r;
    r.pct = (int)(v & 0xFFu);
    r.noBattery = (v & 0x100u) != 0;
    r.onMains = (v & 0x200u) != 0;
    return r;
}
