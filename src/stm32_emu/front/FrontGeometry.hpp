// Written by scripts/device_front/compose.py from geometry.py. Window pixels.
#pragma once
#include <cstdint>

namespace emu_front {

constexpr int32_t WIN_W = 800, WIN_H = 942;
constexpr int32_t LCD_X = 260, LCD_Y = 155, LCD_W = 320, LCD_H = 240;
constexpr int32_t BODY_X = 139, BODY_Y = 118;
constexpr int32_t BODY_W = 561, BODY_H = 780;

// pad centres: columns left to right, rows top to bottom
constexpr int32_t PAD_CX[4] = {266, 369, 471, 574};
constexpr int32_t PAD_CY[4] = {515, 617, 720, 823};
constexpr int32_t PAD_SIZE = 68, PAD_RADIUS = 12;

constexpr int32_t KNOB_CX = 629, KNOB_CY = 296, KNOB_D = 89;

// connectors: along the top edge, down the left edge, right edge, bottom edge
constexpr int32_t IN1_X = 266;
constexpr int32_t IN2_X = 345;
constexpr int32_t USB_X = 420;
constexpr int32_t MIDI_IN_X = 495;
constexpr int32_t MIDI_OUT_X = 574;
constexpr int32_t OUT2_Y = 244;
constexpr int32_t OUT1_Y = 330;
constexpr int32_t I2C_Y = 457;
constexpr int32_t USB2_Y = 517;
constexpr int32_t POWER_Y = 364;
constexpr int32_t SDCARD_X = 464;
constexpr int32_t RESET_X = 539;

} // namespace emu_front
