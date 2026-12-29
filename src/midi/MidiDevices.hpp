/**
 * @file MidiDevices.hpp
 * @brief The computer's MIDI ports and the Bluetooth one: which are open, and
 *        where what comes in on them goes.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace crosspad {
class IMidiOutput;
class MidiInputHandler;
class Stm32MessageHandler;
}

namespace midi_devices {

/// What a CrossPad on USB sends besides notes. Called on the LVGL thread.
struct Controls {
    void (*encoderTurned)(uint8_t position);
    void (*encoderPressed)(bool down);
    crosspad::Stm32MessageHandler* sysEx;
};

/// Open the saved ports, or the ones that call themselves CrossPad, or the
/// first there are. Their notes go to the PadManager. Blocks.
void open(const Controls& controls);

/// Where the pads' notes go out.
crosspad::IMidiOutput& usbOut();

/// Every 3 s: open what came back or was plugged in; @p changed is told on the
/// LVGL thread. From that thread.
void startWatch(void (*changed)());

/// The name of the open port, "" when none is.
std::string openPort(bool isOut);
/// The open input is a CrossPad's.
bool hearsCrossPad();
/// The names of the ports there are. Blocks (100-500 ms on Windows).
std::vector<std::string> list(bool isOut);
/// Open the port of this name ("" = none) in place of the open one and save
/// the pick. Blocks.
void pick(bool isOut, const std::string& port);

#ifdef USE_BLE
/// Start the Bluetooth adapter in the saved mode, join it to @p router and
/// take its notes. Blocks.
void openBle(crosspad::MidiInputHandler& router);
#endif

} // namespace midi_devices
