#pragma once
/**
 * @file LiveView.hpp
 * @brief The CrossPad's state (crosspad-core live/BoardModel.hpp) put into this
 *        process: its kit and song opened from this side's card, its pattern,
 *        its levels -- and the strip above the drawn device that says how the
 *        view is doing.
 *
 * Follow.cpp has the connection and the window; this has what is shown.
 */
#include <cstdint>
#include <string>

#include "lvgl/lvgl.h"

namespace live_view {

enum class State : uint8_t { NotConnected, CatchingUp, Live, DifferentVersion };

struct Link {
    bool connected = false;    ///< in lockstep with a CrossPad
    bool tellsState = false;   ///< its firmware has the state channel
    bool tellsFiles = false;   ///< ... and its card is copied here (LiveCard.hpp)
    bool takesInput = false;   ///< ... and it is operated from here (Control.hpp)
    std::string board;         ///< its name and firmware, "" before it has said
};

/// Every pass of the LVGL thread's loop.
void poll(uint32_t nowMs, const Link& link);
State state();
/// "LIVE", "CATCHING UP" ...
const char* stateName();
/// What is not as it should be, in words; "" for nothing.
std::string note();

/// The strip, on @p screen above the device's picture.
void createStrip(lv_obj_t* screen);

} // namespace live_view
