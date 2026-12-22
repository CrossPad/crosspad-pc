/**
 * @file JackWiring.hpp
 * @brief The device window's sockets joined to the computer's devices: audio
 *        slots, MIDI ports and the serial port.
 */
#pragma once

class Stm32EmuWindow;

namespace jack_wiring {

/// List what the audio sockets offer. Blocks, so before start(), off the LVGL
/// thread.
void listAudioDevices();

/// Show what is open, answer picks, follow what comes and goes, and feed the
/// level meters. LVGL thread, once the devices are up.
void start(Stm32EmuWindow& window);

} // namespace jack_wiring
