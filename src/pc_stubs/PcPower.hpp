// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file PcPower.hpp
 * @brief The host computer's power source, shown as the unit's battery.
 *
 * A worker thread asks SDL every few seconds and writes CrosspadStatus
 * (batteryPct, batteryLow, stm32.chargingStatus); the GUI platform reads
 * pc_power_source() for what the status cannot say. SDL counts only the
 * machine's own supply: the battery of a mouse or a headset (sysfs
 * scope=Device, UPower PowerSupply=false) is not one.
 *
 * CROSSPAD_FAKE_BATTERY replaces the reading: "ac" = no battery, "57" = on
 * battery at 57 %, "57+" = the same on mains.
 *
 * Not in the browser build, whose status is the followed board's.
 */

struct PcPowerReading {
    bool noBattery = false;  ///< mains only: there is no cell to show
    bool onMains = false;    ///< a cell, charging or held full from mains
    int  pct = 100;          ///< 0..100
};

/// Parse a CROSSPAD_FAKE_BATTERY value; false when it is none of the forms.
bool pc_power_parse(const char* text, PcPowerReading& out);

/// Read once, write the status, and keep it current from a worker thread.
void pc_power_start();

/// The last reading.
PcPowerReading pc_power_source();
