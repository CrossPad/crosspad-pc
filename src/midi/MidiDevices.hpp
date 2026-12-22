/**
 * @file MidiDevices.hpp
 * @brief The computer's MIDI ports: which are open, and what comes in on them.
 */
#pragma once

#include "midi/PcMidi.hpp"

#include <string>

class EmuJackPanel;
class Stm32EmuWindow;
namespace crosspad { class Stm32MessageHandler; }

namespace midi_devices {

PcMidi& usb();

/// Port index by name substring (case-insensitive); -1 when none matches.
int findMidiPortByName(const std::string& name, bool isOutput);

/// Where notes, the encoder's CCs and SysEx go. Before open(): RtMidi's thread
/// calls from the first message on.
void setup(Stm32EmuWindow& window, crosspad::Stm32MessageHandler& stm32);

/// The saved ports, or the first that calls itself CrossPad. Blocks.
void open();

/// Every 3 s: open again what is gone, show it on the panel. LVGL thread.
void watch(EmuJackPanel& panel);

} // namespace midi_devices
