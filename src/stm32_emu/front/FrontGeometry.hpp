// Written by scripts/device_front/compose.py from geometry.py. Window pixels.
#pragma once
#include <cstdint>

namespace emu_front {

constexpr int32_t WIN_W = 760, WIN_H = 900;
constexpr int32_t LCD_X = 220, LCD_Y = 99, LCD_W = 320, LCD_H = 240;
constexpr int32_t BODY_X = 99, BODY_Y = 62;
constexpr int32_t BODY_W = 561, BODY_H = 780;

// pad centres: columns left to right, rows top to bottom
constexpr int32_t PAD_CX[4] = {226, 329, 431, 534};
constexpr int32_t PAD_CY[4] = {459, 561, 664, 767};
constexpr int32_t PAD_SIZE = 68, PAD_RADIUS = 12;

constexpr int32_t KNOB_CX = 589, KNOB_CY = 240, KNOB_D = 89;

// connectors: along the top edge, down the left edge, right edge, bottom edge
constexpr int32_t IN1_X = 226;
constexpr int32_t IN2_X = 305;
constexpr int32_t USB_X = 380;
constexpr int32_t MIDI_IN_X = 455;
constexpr int32_t MIDI_OUT_X = 534;
constexpr int32_t OUT2_Y = 188;
constexpr int32_t OUT1_Y = 274;
constexpr int32_t POWER_Y = 308;
constexpr int32_t SDCARD_X = 424;

} // namespace emu_front
