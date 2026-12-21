/**
 * @file EmuJackPanel.cpp
 * @brief The plugs in the CrossPad's sockets, for the PC emulator.
 *
 * A connected socket has a cable in it, an empty one only the outline of the
 * plug that would go there. The audio plugs have the level of their two
 * channels in the barrel. A click on a cable or an outline opens the list of
 * devices.
 */

#include "EmuJackPanel.hpp"
#include "FrontPicture.hpp"
#include "front/FrontGeometry.hpp"
#ifndef __EMSCRIPTEN__
#include "pc_stubs/PcPower.hpp"
#endif
#include <cstdio>
#include <cmath>

CP_FRONT_PNG(cable_in1)
CP_FRONT_PNG(cable_in2)
CP_FRONT_PNG(cable_usb)
CP_FRONT_PNG(cable_midi_in)
CP_FRONT_PNG(cable_midi_out)
CP_FRONT_PNG(cable_out1)
CP_FRONT_PNG(cable_out2)
CP_FRONT_PNG(cable_usb2)
CP_FRONT_PNG(ghost_jack)
CP_FRONT_PNG(ghost_usb)
CP_FRONT_PNG(ghost_side)
CP_FRONT_PNG(ghost_usb2)
CP_FRONT_PNG(ghost_i2c)

/* ── Layout constants ────────────────────────────────────────────────── */

namespace g = emu_front;

// The strips of the level in an audio plug's barrel: how far from the wall
// they start, their length, their width and the space from the plug's middle
static constexpr int32_t VU_FROM = 13, VU_LEN = 34, VU_W = 5, VU_OFF = 2, VU_FRAME = 2;

// Top wall: the name and the device on a flag round the cable
static constexpr int32_t FLAG_W = 72, FLAG_H = 28, FLAG_Y = 12;
// Left wall: the same under the cable, before the plug's barrel
static constexpr int32_t SIDE_TEXT_X = 8, SIDE_TEXT_W = 74, SIDE_TEXT_DY = 13;

static constexpr int32_t HIT_W = 72;             // a socket's click area, across its cable
static constexpr int32_t PLUG_TRAVEL = 18;       // how far out a cable starts when it goes in

static constexpr int32_t DROPDOWN_W = 200;       // the device list, at least
static constexpr int32_t WINDOW_GAP = 4;         // and how near the window's edge it comes

// Colors
static constexpr uint32_t COLOR_NAME       = 0xB4B4BC;
static constexpr uint32_t COLOR_NAME_OFF   = 0x85858D;
static constexpr uint32_t COLOR_DEVICE     = 0x85858D;
static constexpr uint32_t COLOR_GHOST      = 0x8A8A94;

/* ── VU helpers ──────────────────────────────────────────────────────── */

static uint16_t levelToPercent(int16_t val, int base) {
    const int16_t NOISE_GATE = 800;
    if (val < NOISE_GATE) return 0;

    float normalized = (float)val / 32767.0f;
    const float GAIN_MULTIPLIER = 3.5f;
    normalized *= GAIN_MULTIPLIER;
    if (normalized > 1.0f) normalized = 1.0f;

    float db_normalized;
    if (normalized < 0.018f) {
        db_normalized = 0.0f;
    } else {
        float db = 20.0f * log10f(normalized);
        db_normalized = (db + 35.0f) / 35.0f;
        if (db_normalized < 0.0f) db_normalized = 0.0f;
        if (db_normalized > 1.0f) db_normalized = 1.0f;
    }

    uint32_t scaled = (uint32_t)(db_normalized * (float)base);
    return (uint16_t)(scaled > (uint32_t)base ? base : scaled);
}

static lv_color_t vuColor(float percent) {
    if (percent < 0.60f) {
        return lv_color_hex(0x00FF00);
    } else if (percent < 0.85f) {
        float t = (percent - 0.60f) / 0.25f;
        uint8_t red = (uint8_t)(t * 255);
        return lv_color_make(red, 255, 0);
    } else {
        float t = (percent - 0.85f) / 0.15f;
        if (t > 1.0f) t = 1.0f;
        uint8_t green = (uint8_t)((1.0f - t) * 255);
        return lv_color_make(255, green, 0);
    }
}

/* ── create ──────────────────────────────────────────────────────────── */

void EmuJackPanel::create(lv_obj_t* parent)
{
    parent_ = parent;

    static lv_draw_buf_t* ghostJack = CP_FRONT_DECODE(ghost_jack, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* ghostUsb  = CP_FRONT_DECODE(ghost_usb, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* ghostSide = CP_FRONT_DECODE(ghost_side, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* ghostUsb2 = CP_FRONT_DECODE(ghost_usb2, LV_COLOR_FORMAT_A8);
    static lv_draw_buf_t* ghostI2c  = CP_FRONT_DECODE(ghost_i2c, LV_COLOR_FORMAT_A8);

#define CABLE(name) CP_FRONT_DECODE(cable_##name, LV_COLOR_FORMAT_ARGB8888)
    static const struct { JackId id; int32_t at; const char* name; const lv_draw_buf_t *cable, *ghost; } jacks[] = {
        // left wall (OUT 1 is the lower socket)
        { AUDIO_OUT1, g::OUT1_Y,     "OUT 1",    CABLE(out1),     ghostSide },
        { AUDIO_OUT2, g::OUT2_Y,     "OUT 2",    CABLE(out2),     ghostSide },
        { I2C,        g::I2C_Y,      "I2C",      nullptr,         ghostI2c },
        { USB2,       g::USB2_Y,     "USB-C 2",  CABLE(usb2),     ghostUsb2 },
        // top wall, left to right as seen from the front
        { AUDIO_IN1,  g::IN1_X,      "IN 1",     CABLE(in1),      ghostJack },
        { AUDIO_IN2,  g::IN2_X,      "IN 2",     CABLE(in2),      ghostJack },
        { USB,        g::USB_X,      "USB-C",    CABLE(usb),      ghostUsb },
        { MIDI_IN,    g::MIDI_IN_X,  "MIDI IN",  CABLE(midi_in),  ghostJack },
        { MIDI_OUT,   g::MIDI_OUT_X, "MIDI OUT", CABLE(midi_out), ghostJack },
    };
#undef CABLE
    for (const auto& j : jacks) createJack(parent, j.id, j.at, j.name, j.cable, j.ghost);

    // Click anywhere on screen closes all open dropdowns
    lv_obj_add_flag(parent, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(parent, this);
    lv_obj_add_event_cb(parent, onScreenClicked, LV_EVENT_CLICKED, this);
}

/* ── Single jack creation ────────────────────────────────────────────── */

/** A plain filled box that lets the mouse through. */
static lv_obj_t* box(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t radius)
{
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    return o;
}

void EmuJackPanel::createJack(lv_obj_t* parent, JackId id, int32_t at, const char* name,
                              const lv_draw_buf_t* cable, const lv_draw_buf_t* ghost)
{
    Jack& jack = jacks_[id];
    jack.id = id;
    jack.side = (id == AUDIO_OUT1 || id == AUDIO_OUT2 || id == USB2 || id == I2C);

    // A picture ends at the wall, its middle at the socket's.
    auto picture = [&](const lv_draw_buf_t* pic) {
        lv_obj_t* img = lv_image_create(parent);
        if (!pic) return img;
        lv_image_set_src(img, pic);
        const int32_t w = pic->header.w, h = pic->header.h;
        if (jack.side) lv_obj_set_pos(img, g::BODY_X - w, at - h / 2);
        else           lv_obj_set_pos(img, at - w / 2, g::BODY_Y - h);
        return img;
    };
    jack.ghost = picture(ghost);
    lv_obj_set_style_image_recolor(jack.ghost, lv_color_hex(COLOR_GHOST), 0);
    lv_obj_set_style_image_recolor_opa(jack.ghost, LV_OPA_COVER, 0);
    lv_obj_set_style_image_opa(jack.ghost, LV_OPA_40, 0);
    jack.cable = picture(cable);
    lv_obj_add_flag(jack.cable, LV_OBJ_FLAG_HIDDEN);

    // --- The level, in the barrel; part of the cable, so it moves with it ---
    if (id <= AUDIO_IN2 && cable) {
        const int32_t mid = (jack.side ? cable->header.h : cable->header.w) / 2;
        const int32_t end = (jack.side ? cable->header.w : cable->header.h) - VU_FROM;
        const int32_t across[2] = { mid - VU_OFF - VU_W, mid + VU_OFF };
        lv_obj_t** vu[2] = { &jack.vuL, &jack.vuR };
        for (int ch = 0; ch < 2; ch++) {
            const int32_t a = across[ch] - VU_FRAME / 2, l = end - VU_LEN - VU_FRAME / 2;
            const int32_t aw = VU_W + VU_FRAME, lw = VU_LEN + VU_FRAME;
            lv_obj_t* slot = jack.side ? box(jack.cable, l, a, lw, aw, 0x08080A, 2)
                                       : box(jack.cable, a, l, aw, lw, 0x08080A, 2);
            *vu[ch] = box(slot, 0, 0, 0, 0, 0x00FF00, 1);
            lv_obj_align(*vu[ch], jack.side ? LV_ALIGN_RIGHT_MID : LV_ALIGN_BOTTOM_MID,
                         jack.side ? -VU_FRAME / 2 : 0, jack.side ? 0 : -VU_FRAME / 2);
        }
    }

    // --- The socket's name and the device picked for it ---
    int32_t textX, textY, textW;
    if (jack.side) {
        // level with I2C's outline, which has no cable; clear of USB's, which hangs lower
        const int32_t dy = id == I2C ? -6 : id == USB2 ? SIDE_TEXT_DY + 11 : SIDE_TEXT_DY;
        textX = SIDE_TEXT_X, textY = at + dy, textW = SIDE_TEXT_W;
    } else {
        jack.flag = box(parent, at - FLAG_W / 2, FLAG_Y, FLAG_W, FLAG_H, 0x26262B, 3);
        lv_obj_set_style_border_width(jack.flag, 1, 0);
        lv_obj_set_style_border_color(jack.flag, lv_color_hex(0x3C3C43), 0);
        textX = at - FLAG_W / 2 + 4, textY = FLAG_Y + 2, textW = FLAG_W - 8;
    }
    auto makeLabel = [&](int32_t y, const char* text, uint32_t color) {
        lv_obj_t* l = lv_label_create(parent);
        lv_label_set_text(l, text);
        lv_obj_set_pos(l, textX, y);
        lv_obj_set_width(l, textW);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_10, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
        lv_obj_set_style_text_align(l, jack.side ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_remove_flag(l, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
        return l;
    };
    const int32_t line = lv_font_get_line_height(&lv_font_montserrat_10);
    jack.name  = makeLabel(textY, name, COLOR_NAME_OFF);
    jack.label = makeLabel(textY + line + 1, "", COLOR_DEVICE);
    if (jack.side) {
        // two lines, the rest behind dots
        lv_obj_set_height(jack.label, 2 * line + 1);
        lv_label_set_long_mode(jack.label, LV_LABEL_LONG_DOT);
    } else {
        lv_label_set_long_mode(jack.label, LV_LABEL_LONG_SCROLL_CIRCULAR);
    }

    if (id <= USB) createDropdown(jack, parent, at);
    applyConnected(jack);
}

/* What is clicked, and the list of devices it opens. */
void EmuJackPanel::createDropdown(Jack& jack, lv_obj_t* parent, int32_t at)
{
    void* id = (void*)(intptr_t)jack.id;

    // --- What takes the mouse: the cable's whole length ---
    jack.hit = lv_obj_create(parent);
    lv_obj_remove_style_all(jack.hit);
    if (jack.side) {
        lv_obj_set_pos(jack.hit, 0, at - HIT_W / 2 + 6);
        lv_obj_set_size(jack.hit, g::BODY_X, HIT_W);
    } else {
        lv_obj_set_pos(jack.hit, at - HIT_W / 2, 0);
        lv_obj_set_size(jack.hit, HIT_W, g::BODY_Y);
    }
    lv_obj_add_flag(jack.hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(jack.hit, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE));
    lv_group_remove_obj(jack.hit);
    lv_obj_set_user_data(jack.hit, this);
    lv_obj_add_event_cb(jack.hit, onJackClicked, LV_EVENT_CLICKED, id);
    // the outline answers the mouse: something goes in here
    auto hover = [](lv_event_t* e) {
        auto* ghost = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
        lv_obj_set_style_image_opa(ghost, lv_event_get_code(e) == LV_EVENT_HOVER_OVER ? LV_OPA_COVER : LV_OPA_40, 0);
    };
    lv_obj_add_event_cb(jack.hit, hover, LV_EVENT_HOVER_OVER, jack.ghost);
    lv_obj_add_event_cb(jack.hit, hover, LV_EVENT_HOVER_LEAVE, jack.ghost);

    // --- Dropdown ---
    // Above the body on the top layer; a body built on a screen never shown
    // (--lcd) keeps its dropdowns there too, off the LCD's top layer.
    lv_obj_t* scr = lv_obj_get_screen(parent);
    jack.dropdown = lv_dropdown_create(scr == lv_screen_active() ? lv_layer_top() : scr);
    lv_dropdown_set_options(jack.dropdown, "(None)");

    // Only its list is seen; the box itself is a line the list hangs from.
    lv_obj_remove_style_all(jack.dropdown);
    lv_obj_set_size(jack.dropdown, DROPDOWN_W, 1);
    lv_obj_set_style_text_opa(jack.dropdown, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_opa(jack.dropdown, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_remove_flag(jack.dropdown, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE));
    lv_group_remove_obj(jack.dropdown);
    lv_dropdown_set_dir(jack.dropdown, LV_DIR_BOTTOM);
    if (jack.side) lv_obj_set_pos(jack.dropdown, g::BODY_X + 4, at - 14);
    else           lv_obj_set_pos(jack.dropdown, at - DROPDOWN_W / 2, g::BODY_Y + 2);

    lv_obj_t* list = lv_dropdown_get_list(jack.dropdown);
    lv_obj_set_style_text_font(list, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(list, lv_color_hex(0xDDDDDD), 0);
    lv_obj_set_style_text_line_space(list, 9, 0);
    lv_obj_set_style_pad_hor(list, 10, 0);
    lv_obj_set_style_pad_ver(list, 7, 0);
    lv_obj_set_style_bg_color(list, lv_color_hex(0x2A2A2E), 0);
    lv_obj_set_style_border_color(list, lv_color_hex(0x55555C), 0);
    lv_obj_set_style_border_width(list, 1, 0);
    lv_obj_set_style_radius(list, 4, 0);
    lv_obj_set_style_max_width(list, g::WIN_W - 2 * WINDOW_GAP, 0);

    // Hidden by default
    lv_obj_add_flag(jack.dropdown, LV_OBJ_FLAG_HIDDEN);

    lv_obj_set_user_data(jack.dropdown, this);
    lv_obj_add_event_cb(jack.dropdown, onDropdownChanged,
                        LV_EVENT_VALUE_CHANGED, id);
    lv_obj_add_event_cb(jack.dropdown, onDropdownListCreated,
                        LV_EVENT_READY, id);
}

/* ── In or out ───────────────────────────────────────────────────────── */

void EmuJackPanel::applyConnected(Jack& jack)
{
    auto show = [](lv_obj_t* o, bool on) {
        if (!o) return;
        if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        else    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    };
    show(jack.cable, jack.connected);
    show(jack.flag, jack.connected);
    show(jack.ghost, !jack.connected);
    lv_obj_set_style_text_color(jack.name, lv_color_hex(jack.connected ? COLOR_NAME : COLOR_NAME_OFF), 0);

    lv_anim_exec_xcb_t slide = jack.side
        ? +[](void* o, int32_t v) { lv_obj_set_style_translate_x((lv_obj_t*)o, -v, 0); }
        : +[](void* o, int32_t v) { lv_obj_set_style_translate_y((lv_obj_t*)o, -v, 0); };
    lv_anim_delete(jack.cable, slide);
    if (!jack.connected) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, jack.cable);
    lv_anim_set_exec_cb(&a, slide);
    lv_anim_set_values(&a, PLUG_TRAVEL, 0);
    lv_anim_set_duration(&a, 180);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_start(&a);
}

/* ── Level ───────────────────────────────────────────────────────────── */

void EmuJackPanel::updateVu(Jack& jack)
{
    if (!jack.vuL || !jack.vuR) return;
    const struct { lv_obj_t* bar; int16_t level; } ch[] = { { jack.vuL, jack.levelL }, { jack.vuR, jack.levelR } };
    for (const auto& c : ch) {
        const int32_t len = levelToPercent(c.level, VU_LEN);
        // away from the device
        if (jack.side) lv_obj_set_size(c.bar, len, VU_W);
        else           lv_obj_set_size(c.bar, VU_W, len);
        lv_obj_set_style_bg_color(c.bar, vuColor((float)len / VU_LEN), 0);
    }
}

/* ── Public API ──────────────────────────────────────────────────────── */

void EmuJackPanel::setDeviceName(JackId id, const std::string& name)
{
    if (id < 0 || id >= JACK_COUNT) return;
    Jack& jack = jacks_[id];
    if (jack.label) lv_label_set_text(jack.label, name.c_str());
}

void EmuJackPanel::setConnected(JackId id, bool connected)
{
    if (id < 0 || id >= JACK_COUNT) return;
    if (jacks_[id].connected == connected) return;
    jacks_[id].connected = connected;
    applyConnected(jacks_[id]);
}

void EmuJackPanel::setLevel(JackId id, int16_t left, int16_t right)
{
    if (id < 0 || id >= JACK_COUNT) return;
    jacks_[id].levelL = left;
    jacks_[id].levelR = right;
}

void EmuJackPanel::setDeviceList(JackId id,
                                  const std::vector<std::string>& devices,
                                  int currentIndex)
{
    if (id < 0 || id >= JACK_COUNT) return;
    Jack& jack = jacks_[id];
    if (!jack.dropdown) return;

    // Build newline-separated options string for LVGL dropdown
    std::string opts;
    for (size_t i = 0; i < devices.size(); i++) {
        if (i > 0) opts += '\n';
        opts += devices[i];
    }

    lv_dropdown_set_options(jack.dropdown, opts.c_str());
    if (currentIndex >= 0 && currentIndex < (int)devices.size()) {
        lv_dropdown_set_selected(jack.dropdown, (uint32_t)currentIndex);
    }
}

void EmuJackPanel::setOnDeviceSelected(DeviceSelectedCb cb)
{
    deviceSelectedCb_ = std::move(cb);
}

void EmuJackPanel::update()
{
    // The levels of the connected audio jacks
    for (int i = 0; i <= AUDIO_IN2; i++) {
        if (jacks_[i].connected) {
            updateVu(jacks_[i]);
        }
    }
#ifndef __EMSCRIPTEN__
    // The second USB is the charger's
    const PcPowerReading power = pc_power_source();
    const bool charger = power.noBattery || power.onMains;
    if (charger != jacks_[USB2].connected) {
        setConnected(USB2, charger);
        setDeviceName(USB2, charger ? "power" : "");
    }
#endif
}

/* ── Close all dropdowns ─────────────────────────────────────────────── */

void EmuJackPanel::closeAllDropdowns(int exceptJackId)
{
    for (int i = 0; i < JACK_COUNT; i++) {
        if (i == exceptJackId) continue;
        if (jacks_[i].dropdown && !lv_obj_has_flag(jacks_[i].dropdown, LV_OBJ_FLAG_HIDDEN)) {
            lv_dropdown_close(jacks_[i].dropdown);
            lv_obj_add_flag(jacks_[i].dropdown, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ── Event callbacks ─────────────────────────────────────────────────── */

void EmuJackPanel::onScreenClicked(lv_event_t* e)
{
    lv_obj_t* target = (lv_obj_t*)lv_event_get_target(e);
    auto* self = static_cast<EmuJackPanel*>(lv_event_get_user_data(e));
    if (!self) return;

    // Only close if the click target is the screen itself (not a jack)
    if (target == self->parent_) {
        self->closeAllDropdowns();
    }
}

void EmuJackPanel::onJackClicked(lv_event_t* e)
{
    lv_obj_t* target = (lv_obj_t*)lv_event_get_target(e);
    auto* self = static_cast<EmuJackPanel*>(lv_obj_get_user_data(target));
    int jackId = (int)(intptr_t)lv_event_get_user_data(e);

    if (!self || jackId < 0 || jackId >= JACK_COUNT) return;

    Jack& jack = self->jacks_[jackId];
    if (!jack.dropdown) return;

    // Toggle dropdown visibility
    if (lv_obj_has_flag(jack.dropdown, LV_OBJ_FLAG_HIDDEN)) {
        // Close all other dropdowns first
        self->closeAllDropdowns(jackId);
        lv_obj_remove_flag(jack.dropdown, LV_OBJ_FLAG_HIDDEN);
        lv_dropdown_open(jack.dropdown);
        // as wide as its longest name: kept inside the window
        lv_obj_t* list = lv_dropdown_get_list(jack.dropdown);
        const int32_t right = g::WIN_W - WINDOW_GAP - lv_obj_get_width(list);
        lv_obj_set_x(list, LV_CLAMP(WINDOW_GAP, lv_obj_get_x(list), LV_MAX(WINDOW_GAP, right)));
    } else {
        lv_dropdown_close(jack.dropdown);
        lv_obj_add_flag(jack.dropdown, LV_OBJ_FLAG_HIDDEN);
    }
}

void EmuJackPanel::onDropdownChanged(lv_event_t* e)
{
    lv_obj_t* target = (lv_obj_t*)lv_event_get_target(e);
    auto* self = static_cast<EmuJackPanel*>(lv_obj_get_user_data(target));
    int jackId = (int)(intptr_t)lv_event_get_user_data(e);

    if (!self || jackId < 0 || jackId >= JACK_COUNT) return;

    uint32_t selected = lv_dropdown_get_selected(target);

    // Close and hide dropdown after selection
    lv_dropdown_close(target);
    lv_obj_add_flag(target, LV_OBJ_FLAG_HIDDEN);

    printf("[JackPanel] Jack %d: selected device index %u\n", jackId, selected);

    if (self->deviceSelectedCb_) {
        self->deviceSelectedCb_(jackId, selected);
    }
}

void EmuJackPanel::onDropdownListCreated(lv_event_t* e)
{
    // When a dropdown list opens, close all other dropdowns
    lv_obj_t* dropdown = (lv_obj_t*)lv_event_get_target(e);
    auto* self = static_cast<EmuJackPanel*>(lv_obj_get_user_data(dropdown));
    if (!self) return;

    // Find which jack this dropdown belongs to
    for (int i = 0; i < JACK_COUNT; i++) {
        if (self->jacks_[i].dropdown == dropdown) {
            self->closeAllDropdowns(i);
            break;
        }
    }
}
