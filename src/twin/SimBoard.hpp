#pragma once
/**
 * @file SimBoard.hpp
 * @brief This simulator plays the CrossPad a view follows.
 *
 * CROSSPAD_TWIN_LISTEN=<port> gives it the board's side of the protocol --
 * crosspad-gui's twin_mirror, the very code the firmware runs, and the TWIN_*
 * verbs a view asks -- on a local socket in place of USB MIDI:
 *
 *   CROSSPAD_TWIN_LISTEN=19912 bin/CrossPad --lcd      # the device
 *   bin/CrossPad --follow tcp:127.0.0.1:19912          # its view
 *
 * For tests (scripts/twin_check.py) and for working on a view with no board.
 * With --lcd: the mirror sends panel coordinates.
 */
#include "lvgl/lvgl.h"

namespace sim_board {

/// LVGL task, once the launcher is there and before the swipes are attached.
void start();

/// The firmware's question to a hand alone (its USB serial prompt): up until
/// answered here. LVGL task.
void ask();
/// "none", "up", "allowed" or "denied": the last one.
const char* asked();

} // namespace sim_board
