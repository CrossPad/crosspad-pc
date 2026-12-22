/**
 * @file JackWiring.hpp
 * @brief The device window's sockets joined to the computer's devices: audio
 *        slots, MIDI ports and the serial port.
 */
#pragma once

class EmuJackPanel;

namespace jack_wiring {

/// Show what is open, answer picks, follow what comes and goes, and feed the
/// level meters. LVGL thread, once the devices are up.
void start(EmuJackPanel& panel);

} // namespace jack_wiring
