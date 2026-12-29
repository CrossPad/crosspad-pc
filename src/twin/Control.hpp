#pragma once
/**
 * @file Control.hpp
 * @brief The computer's side of crosspad-core live/InputWire.hpp: this window's
 *        mouse, wheel and keys, sent to the CrossPad it shows.
 *
 * Nothing is done here: what the CrossPad makes of an input comes back as a
 * frame of the mirror, in one order with its own. So the picture is one round
 * trip behind the hand; the pointer is the system's, which is not.
 */
#include <cstddef>
#include <cstdint>
#include <functional>

#include "crosspad/control/PadInput.hpp"
#include "lvgl/lvgl.h"

namespace twin_control {

/// LVGL thread. @p device: all of the CrossPad is drawn, its pads, knob and power button too.
void start(lv_display_t* disp, bool device, std::function<void(const uint8_t*, size_t)> send);

/// Every pass of the LVGL thread's loop. @p ready: a CrossPad is there that takes inputs.
void poll(double nowMs, bool ready);
/// Inputs go to the CrossPad now.
bool ready();

/// Its answers, on the port's thread.
void onFrame(const uint8_t* d, size_t n);
/// Why it did not take the last input, for a moment after; "" for none.
const char* refusal();

/* The other ways in: the keyboard's pads, the control port. Any thread. */
void pad(crosspad::control::PadInput kind, uint8_t pad, uint8_t value);
/// The power button's halves: a tap is a click, held for half a second a hold.
void powerButton(bool down);
void power(bool hold);

/// A place of the window that is the view's own: a click there calls @p clicked.
void setButton(lv_obj_t* button, void (*clicked)());

} // namespace twin_control
