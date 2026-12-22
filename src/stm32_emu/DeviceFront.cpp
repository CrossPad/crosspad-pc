/**
 * @file DeviceFront.cpp
 * @brief The front of the CrossPad: the rendered picture and its live layers.
 */

#include "DeviceFront.hpp"
#include "FrontPicture.hpp"
#include "front/FrontGeometry.hpp"

#include <cmath>
#include <cstdio>

#include <crosspad/pad/PadManager.hpp>
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/components/ui_toast.h"
#ifndef __EMSCRIPTEN__
#include "fw/PcFirmware.hpp"
#endif

CP_FRONT_PNG(front)
CP_FRONT_PNG(pad_face)
CP_FRONT_PNG(pad_hot)
CP_FRONT_PNG(pad_glow)
CP_FRONT_PNG(knob)
CP_FRONT_PNG(knob_light)

namespace g = emu_front;

/* ── Pictures ─────────────────────────────────────────────────────────── */

/** An image (or with no picture, nothing) centred on a window point. It takes
 *  no input: what is clickable lies over it. */
static lv_obj_t* centred(lv_obj_t* parent, const lv_draw_buf_t* pic, int32_t cx, int32_t cy)
{
    lv_obj_t* img = lv_image_create(parent);
    if (pic) {
        lv_image_set_src(img, pic);
        lv_obj_set_pos(img, cx - (int32_t)pic->header.w / 2, cy - (int32_t)pic->header.h / 2);
    }
    return img;
}

/** An invisible object that takes the mouse. */
static lv_obj_t* hitArea(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(obj, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE));
    return obj;
}

/* ── Build ────────────────────────────────────────────────────────────── */

void DeviceFront::create(lv_obj_t* parent, LedSource leds)
{
    leds_ = leds;

    static lv_draw_buf_t* front = CP_FRONT_DECODE(front, LV_COLOR_FORMAT_XRGB8888);
    centred(parent, front, g::WIN_W / 2, g::WIN_H / 2);

    createPads(parent);
    createKnob(parent);
    createPowerButton(parent);
#ifndef __EMSCRIPTEN__
    createResetButton(parent);
#endif
}

static void onPadEvent(lv_event_t* e)
{
    const auto pad = (uint8_t)(intptr_t)lv_event_get_user_data(e);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        crosspad::getPadManager().handlePadPress(pad, 127);
        printf("[VirtualPad] Pad %d pressed\n", pad);
    } else {
        crosspad::getPadManager().handlePadRelease(pad);
        printf("[VirtualPad] Pad %d released\n", pad);
    }
}

void DeviceFront::createPads(lv_obj_t* parent)
{
    static lv_draw_buf_t* face = CP_FRONT_DECODE(pad_face, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* hot  = CP_FRONT_DECODE(pad_hot, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* glow = CP_FRONT_DECODE(pad_glow, LV_COLOR_FORMAT_A8);

    auto layer = [&](const lv_draw_buf_t* pic, int idx) {
        lv_obj_t* img = centred(parent, pic, g::PAD_CX[idx % 4], g::PAD_CY[3 - idx / 4]);
        lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
        return img;
    };

    /* One layer at a time over the whole grid, so a pad's spill never lies
     * over its neighbour's cap. */
    for (int i = 0; i < 16; i++) pads_[i].glow = layer(glow, i);
    for (int i = 0; i < 16; i++) pads_[i].face = layer(face, i);
    for (int i = 0; i < 16; i++) pads_[i].hot  = layer(hot, i);
    for (int i = 0; i < 16; i++) {
        pads_[i].shade = layer(face, i);
        lv_obj_set_style_image_recolor(pads_[i].shade, lv_color_hex(0x100828), 0);
        lv_obj_set_style_image_opa(pads_[i].shade, 55, 0);
    }
    for (int i = 0; i < 16; i++) {
        constexpr int32_t HIT = g::PAD_SIZE + 6;
        pads_[i].hit = hitArea(parent, g::PAD_CX[i % 4] - HIT / 2, g::PAD_CY[3 - i / 4] - HIT / 2, HIT, HIT);
        lv_obj_add_event_cb(pads_[i].hit, onPadEvent, LV_EVENT_PRESSED, (void*)(intptr_t)i);
        lv_obj_add_event_cb(pads_[i].hit, onPadEvent, LV_EVENT_RELEASED, (void*)(intptr_t)i);
        lv_obj_add_event_cb(pads_[i].hit, onPadEvent, LV_EVENT_PRESS_LOST, (void*)(intptr_t)i);
    }
}

void DeviceFront::createKnob(lv_obj_t* parent)
{
    static lv_draw_buf_t* knob  = CP_FRONT_DECODE(knob, LV_COLOR_FORMAT_ARGB8888);
    static lv_draw_buf_t* light = CP_FRONT_DECODE(knob_light, LV_COLOR_FORMAT_ARGB8888);

    knob_      = centred(parent, knob, g::KNOB_CX, g::KNOB_CY);
    knobLight_ = centred(parent, light, g::KNOB_CX, g::KNOB_CY);
    lv_image_set_antialias(knob_, true);
    for (lv_obj_t* o : { knob_, knobLight_ })
        lv_obj_set_style_image_recolor(o, lv_color_black(), 0);

    knobHit_ = hitArea(parent, g::KNOB_CX - g::KNOB_D / 2, g::KNOB_CY - g::KNOB_D / 2,
                       g::KNOB_D, g::KNOB_D);
    lv_obj_set_style_radius(knobHit_, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(knobHit_, LV_OBJ_FLAG_ADV_HITTEST);
}

static void onPowerEvent(lv_event_t* e)
{
    /* The hardware button's two gestures (short = back, 0.5 s = drawer), split
     * in crosspad-gui's power_gesture so the emulation cannot drift from it. */
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) crosspad_gui::powerButtonPress();
    else crosspad_gui::powerButtonRelease();
}

void DeviceFront::createPowerButton(lv_obj_t* parent)
{
    /* On the right wall; from the front only its tip shows past the board. */
    const int32_t edge = g::BODY_X + g::BODY_W;

    powerSunk_ = lv_obj_create(parent);
    lv_obj_remove_style_all(powerSunk_);
    lv_obj_set_pos(powerSunk_, edge + 2, g::POWER_Y - 21);
    lv_obj_set_size(powerSunk_, 5, 41);
    lv_obj_set_style_bg_color(powerSunk_, lv_color_hex(0x111113), 0);
    lv_obj_set_style_bg_opa(powerSunk_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(powerSunk_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(powerSunk_, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* hit = hitArea(parent, edge - 10, g::POWER_Y - 26, 44, 52);
    lv_obj_add_event_cb(hit, onPowerEvent, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(hit, onPowerEvent, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(hit, onPowerEvent, LV_EVENT_PRESS_LOST, nullptr);

    powerIcon_ = lv_label_create(parent);
    lv_label_set_text(powerIcon_, LV_SYMBOL_POWER);
    lv_obj_set_style_text_font(powerIcon_, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(powerIcon_, lv_color_hex(0x77777F), 0);
    lv_obj_set_pos(powerIcon_, edge + 16, g::POWER_Y - 7);
}

#ifndef __EMSCRIPTEN__
void DeviceFront::createResetButton(lv_obj_t* parent)
{
    /* A pinhole in the bottom wall, which the front does not show: drawn under
     * the edge, like the card slot beside it. */
    constexpr int32_t HOLE = 15, PIN = 7;
    const int32_t cy = g::BODY_Y + g::BODY_H + 13;

    lv_obj_t* hole = hitArea(parent, g::RESET_X - HOLE / 2, cy - HOLE / 2, HOLE, HOLE);
    lv_obj_set_ext_click_area(hole, 6);
    lv_obj_set_style_radius(hole, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(hole, lv_color_hex(0x060608), 0);
    lv_obj_set_style_bg_opa(hole, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(hole, 1, 0);
    lv_obj_set_style_border_color(hole, lv_color_hex(0x4A4A52), 0);
    lv_obj_set_style_border_color(hole, lv_color_hex(0xB4B4BC), LV_STATE_HOVERED);

    lv_obj_t* pin = lv_obj_create(hole);
    lv_obj_remove_style_all(pin);
    lv_obj_set_size(pin, PIN, PIN);
    lv_obj_center(pin);
    lv_obj_set_style_radius(pin, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(pin, lv_color_hex(0x6A6A72), 0);
    lv_obj_set_style_bg_opa(pin, LV_OPA_COVER, 0);
    lv_obj_remove_flag(pin, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hole, [](lv_event_t* e) {
        const lv_event_code_t code = lv_event_get_code(e);
        if (code != LV_EVENT_PRESSED && code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
        lv_obj_set_style_bg_color(static_cast<lv_obj_t*>(lv_event_get_user_data(e)),
                                  lv_color_hex(code == LV_EVENT_PRESSED ? 0x2A2A30 : 0x6A6A72), 0);
    }, LV_EVENT_ALL, pin);
    lv_obj_add_event_cb(hole, [](lv_event_t*) {
        // does not come back when it works
        if (!pc_fw::restartSelf()) ui_toast_show("Could not restart", 3000, UI_TOAST_ERROR);
    }, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, "RST");
    lv_obj_set_style_text_font(label, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0x999999), 0);
    lv_obj_set_pos(label, g::RESET_X + HOLE / 2 + 6, cy - lv_font_get_line_height(&lv_font_montserrat_10) / 2);
}
#endif

/* ── Live state ───────────────────────────────────────────────────────── */

void DeviceFront::setLight(Pad& pad, const crosspad::RgbColor& c)
{
    const uint8_t max = LV_MAX(c.R, LV_MAX(c.G, c.B));
    lv_obj_t* layers[] = { pad.glow, pad.face, pad.hot };
    if (max <= 2) {
        for (lv_obj_t* o : layers) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    /* The eye's answer to a LED, not the strip's: a dim colour is still a
     * clearly coloured pad. So the hue at full strength, the level as how
     * much of it covers the white silicone. */
    const float level = powf(max / 255.0f, 0.3f) * LV_MIN(1.0f, max / 8.0f);
    const lv_color_t hue = lv_color_make(c.R * 255 / max, c.G * 255 / max, c.B * 255 / max);
    const lv_color_t core = lv_color_mix(lv_color_white(), hue, 165);

    lv_obj_set_style_image_recolor(pad.glow, hue, 0);
    lv_obj_set_style_image_opa(pad.glow, (lv_opa_t)(210 * level), 0);
    lv_obj_set_style_image_recolor(pad.face, hue, 0);
    lv_obj_set_style_image_opa(pad.face, (lv_opa_t)(225 * level), 0);
    lv_obj_set_style_image_recolor(pad.hot, core, 0);
    lv_obj_set_style_image_opa(pad.hot, (lv_opa_t)(235 * level), 0);
    for (lv_obj_t* o : layers) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}

void DeviceFront::update()
{
    auto& pads = crosspad::getPadManager();
    for (int i = 0; i < 16; i++) {
        Pad& pad = pads_[i];
        const crosspad::RgbColor c = leds_ ? leds_((uint16_t)i) : pads.getPadColor((uint8_t)i);
        const uint32_t rgb = (uint32_t)c.R << 16 | (uint32_t)c.G << 8 | c.B;
        if (rgb != pad.color) {
            pad.color = rgb;
            setLight(pad, c);
        }
        /* Down by any hand: the mouse, a key, MIDI, the control port. */
        const bool down = pads.isPadPressed((uint8_t)i);
        if (down != pad.down) {
            pad.down = down;
            if (down) lv_obj_remove_flag(pad.shade, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(pad.shade, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Half the way each time: a step at once is nearly the 20 degrees between
     * two flutes, which reads as a small turn the other way. */
    int32_t left = (angle_ - drawnAngle_) % 3600;
    if (left > 1800) left -= 3600;
    if (left < -1800) left += 3600;
    if (left != 0) {
        drawnAngle_ = LV_ABS(left) < 10 ? angle_ : (drawnAngle_ + left / 2 + 3600) % 3600;
        lv_image_set_rotation(knob_, drawnAngle_);
    }

    const bool down = knobPushed_ || lv_obj_has_state(knobHit_, LV_STATE_PRESSED);
    if (down != knobDown_) {
        knobDown_ = down;
        for (lv_obj_t* o : { knob_, knobLight_ }) {
            lv_image_set_scale(o, down ? 244 : 256);
            lv_obj_set_style_image_recolor_opa(o, down ? 50 : 0, 0);
        }
    }

    /* The mouse on it, the right mouse button, Space, Ctrl, the control port. */
    const bool power = crosspad_gui::powerButtonDown();
    if (power != powerDown_) {
        powerDown_ = power;
        if (power) lv_obj_remove_flag(powerSunk_, LV_OBJ_FLAG_HIDDEN);
        else       lv_obj_add_flag(powerSunk_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(powerIcon_, lv_color_hex(power ? 0xFFFFFF : 0x77777F), 0);
    }
}

/* ── Encoder ──────────────────────────────────────────────────────────── */

void DeviceFront::handleWheelDelta(int dy)
{
    angle_ = (angle_ + dy * 150) % 3600;    // 15 degrees per wheel step
    if (angle_ < 0) angle_ += 3600;
}

void DeviceFront::setFromCC(uint8_t value, uint8_t ccRange, uint8_t stepsPerRev)
{
    if (ccRange == 0 || stepsPerRev == 0) return;
    if (lastCC_ < 0) {          // the first value only says where the counter is
        lastCC_ = value;
        return;
    }
    int delta = (int)value - (int)lastCC_;
    if (delta >  ccRange / 2) delta -= ccRange;
    if (delta < -ccRange / 2) delta += ccRange;
    lastCC_ = value;

    // one detent = a turn / stepsPerRev; negated to turn the way the knob does
    angle_ = (angle_ - delta * 3600 / stepsPerRev) % 3600;
    if (angle_ < 0) angle_ += 3600;
}
