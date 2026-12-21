/**
 * @file DeviceFront.cpp
 * @brief The front of the CrossPad: the rendered picture and its live layers.
 */

#include "DeviceFront.hpp"
#include "front/FrontGeometry.hpp"

#include <cmath>
#include <cstdio>

#include <crosspad/pad/PadManager.hpp>
#include "crosspad-gui/components/power_gesture.h"
/* C only: the header puts its C++ wrappers inside extern "C". */
#define LODEPNG_NO_COMPILE_CPP
#include "lvgl/src/libs/lodepng/lodepng.h"

/* The PNGs of src/stm32_emu/front/, embedded by CMake (cmake/embed_file.cmake). */
#define CP_FRONT_PNG(name) \
    extern "C" const unsigned char cp_front_##name[]; \
    extern "C" const size_t cp_front_##name##_len;
CP_FRONT_PNG(front)
CP_FRONT_PNG(pad_face)
CP_FRONT_PNG(pad_hot)
CP_FRONT_PNG(pad_glow)
CP_FRONT_PNG(knob)
CP_FRONT_PNG(knob_light)
#undef CP_FRONT_PNG

namespace g = emu_front;

/* ── Pictures ─────────────────────────────────────────────────────────── */

/* Decoded once and kept: LVGL's image cache is far smaller than the window's
 * picture, which would be unpacked again on every redraw. */
static lv_draw_buf_t* decode(const unsigned char* png, size_t len, lv_color_format_t cf)
{
    unsigned char* out = nullptr;
    unsigned w = 0, h = 0;
    /* LVGL's lodepng hands back a draw buffer: ARGB8888 sized, RGBA ordered. */
    if (lodepng_decode32(&out, &w, &h, png, len) != 0 || !out) {
        printf("[STM32 EMU] a picture of the device front does not decode\n");
        return nullptr;
    }
    lv_draw_buf_t* rgba = reinterpret_cast<lv_draw_buf_t*>(out);

    if (cf == LV_COLOR_FORMAT_A8) {
        lv_draw_buf_t* mask = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_A8, 0);
        if (mask) {
            for (unsigned y = 0; y < h; y++) {
                const uint8_t* src = rgba->data + y * rgba->header.stride;
                uint8_t* dst = mask->data + y * mask->header.stride;
                for (unsigned x = 0; x < w; x++) dst[x] = src[x * 4];
            }
        }
        lv_draw_buf_destroy(rgba);
        return mask;
    }

    for (unsigned y = 0; y < h; y++) {
        uint8_t* p = rgba->data + y * rgba->header.stride;
        for (unsigned x = 0; x < w; x++, p += 4) {
            const uint8_t r = p[0];
            p[0] = p[2];
            p[2] = r;
        }
    }
    rgba->header.cf = cf;
    return rgba;
}

#define DECODE(name, cf) decode(cp_front_##name, cp_front_##name##_len, cf)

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

    static lv_draw_buf_t* front = DECODE(front, LV_COLOR_FORMAT_XRGB8888);
    centred(parent, front, g::WIN_W / 2, g::WIN_H / 2);

    createPads(parent);
    createKnob(parent);
    createPowerButton(parent);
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
    static lv_draw_buf_t* face = DECODE(pad_face, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* hot  = DECODE(pad_hot, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* glow = DECODE(pad_glow, LV_COLOR_FORMAT_A8);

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
    static lv_draw_buf_t* knob  = DECODE(knob, LV_COLOR_FORMAT_ARGB8888);
    static lv_draw_buf_t* light = DECODE(knob_light, LV_COLOR_FORMAT_ARGB8888);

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
    lv_obj_set_pos(powerSunk_, edge + 3, g::POWER_Y - 24);
    lv_obj_set_size(powerSunk_, 6, 48);
    lv_obj_set_style_bg_color(powerSunk_, lv_color_hex(0x17171A), 0);
    lv_obj_set_style_bg_opa(powerSunk_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(powerSunk_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(powerSunk_, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* hit = hitArea(parent, edge - 10, g::POWER_Y - 26, 44, 52);
    lv_obj_add_event_cb(hit, onPowerEvent, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(hit, onPowerEvent, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(hit, onPowerEvent, LV_EVENT_PRESS_LOST, nullptr);
    lv_obj_add_event_cb(hit, [](lv_event_t* e) {
        auto* sunk = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
        if (lv_event_get_code(e) == LV_EVENT_PRESSED) lv_obj_remove_flag(sunk, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(sunk, LV_OBJ_FLAG_HIDDEN);
    }, LV_EVENT_ALL, powerSunk_);

    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, LV_SYMBOL_POWER);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0x77777F), 0);
    lv_obj_set_pos(label, edge + 16, g::POWER_Y - 7);
}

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
    const lv_color_t core = lv_color_mix(lv_color_white(), hue, 140);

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

    if (lv_image_get_rotation(knob_) != angle_) lv_image_set_rotation(knob_, angle_);

    const bool down = knobPushed_ || lv_obj_has_state(knobHit_, LV_STATE_PRESSED);
    if (down != knobDown_) {
        knobDown_ = down;
        for (lv_obj_t* o : { knob_, knobLight_ }) {
            lv_image_set_scale(o, down ? 244 : 256);
            lv_obj_set_style_image_recolor_opa(o, down ? 50 : 0, 0);
        }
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
