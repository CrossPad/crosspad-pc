#pragma once

/**
 * @file DeviceFront.hpp
 * @brief The front of the CrossPad as the simulator draws it.
 *
 * A picture of the device (src/stm32_emu/front/, rendered from its model by
 * scripts/device_front/) with the parts that move on top of it in register:
 * the light of each pad, its pressed state, the encoder knob, the power
 * button and the reset button. The LCD is not part of it: Stm32EmuWindow puts its container on
 * the picture's black glass.
 */

#include "lvgl/lvgl.h"
#include "crosspad/led/RgbColor.hpp"
#include <cstdint>

class DeviceFront {
public:
    /// The LED of pad @p idx (0 = PAD 1, bottom left).
    using LedSource = crosspad::RgbColor (*)(uint16_t idx);

    /// Build on @p parent, which is the whole window.
    void create(lv_obj_t* parent, LedSource leds);

    /// Pads, knob and button as they are now; call from a timer (~30 fps).
    void update();

    /// Turn the knob by mouse wheel steps.
    void handleWheelDelta(int dy);

    /// The knob's push.
    void handleEncoderPress(bool pressed) { knobPushed_ = pressed; }

    /// Turn the knob to follow a CC counter (the board's encoder over MIDI).
    void setFromCC(uint8_t value, uint8_t ccRange, uint8_t stepsPerRev);

private:
    struct Pad {
        lv_obj_t* glow  = nullptr;
        lv_obj_t* face  = nullptr;
        lv_obj_t* hot   = nullptr;
        lv_obj_t* shade = nullptr;   ///< the cap while it is down
        lv_obj_t* hit   = nullptr;
        uint32_t  color = 0;         ///< the LED last drawn, 0xRRGGBB
        bool      down  = false;
    };

    void createPads(lv_obj_t* parent);
    void createKnob(lv_obj_t* parent);
    void createPowerButton(lv_obj_t* parent);
    void createResetButton(lv_obj_t* parent);
    void setLight(Pad& pad, const crosspad::RgbColor& c);

    LedSource leds_ = nullptr;
    Pad       pads_[16];

    lv_obj_t* knob_      = nullptr;
    lv_obj_t* knobLight_ = nullptr;
    lv_obj_t* knobHit_   = nullptr;
    int32_t   angle_     = 0;        ///< 0.1 degrees
    int32_t   drawnAngle_ = 0;       ///< on its way to angle_
    int32_t   lastCC_    = -1;
    bool      knobPushed_ = false;
    bool      knobDown_   = false;   ///< as drawn

    lv_obj_t* powerSunk_ = nullptr;  ///< covers the button's tip while pressed
    lv_obj_t* powerIcon_ = nullptr;
    bool      powerDown_ = false;    ///< as drawn
};
