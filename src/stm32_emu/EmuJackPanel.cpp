/**
 * @file EmuJackPanel.cpp
 * @brief Visual audio/MIDI jack connectors for the CrossPad PC emulator.
 *
 * Jack bars act as live VU meters when connected: the bar fills with a
 * green-yellow-red gradient proportional to audio level. When disconnected,
 * the bar is a solid gray rectangle. All jacks are clickable for device
 * selection via dropdown.
 */

#include "EmuJackPanel.hpp"
#include "front/FrontGeometry.hpp"
#include <cstdio>
#include <cmath>

/* ── Layout constants ────────────────────────────────────────────────── */

namespace g = emu_front;

// The sockets along the top wall: a tab over each, its name above the tab
static constexpr int32_t TOP_BAR_W = 46, TOP_BAR_H = 14;
static constexpr int32_t TOP_BAR_Y = g::BODY_Y - TOP_BAR_H - 5;
static constexpr int32_t TOP_LBL_W = 72;
static constexpr int32_t TOP_LBL_Y = TOP_BAR_Y - 17;

// The two outputs on the left wall
static constexpr int32_t SIDE_BAR_W = 14, SIDE_BAR_H = 56;
static constexpr int32_t SIDE_BAR_X = g::BODY_X - SIDE_BAR_W - 9;
static constexpr int32_t SIDE_LBL_X = 4;
static constexpr int32_t SIDE_LBL_W = SIDE_BAR_X - SIDE_LBL_X - 6;

static constexpr int32_t DROPDOWN_W = 200;

// Colors
static constexpr uint32_t COLOR_DISCONNECTED = 0x555555;
static constexpr uint32_t COLOR_CONNECTED    = 0x00CC66;
static constexpr uint32_t COLOR_MIDI_CONN    = 0x3399FF;
static constexpr uint32_t COLOR_USB_CONN     = 0xFF9900;
static constexpr uint32_t COLOR_VU_BG        = 0x0A0A0C;
static constexpr uint32_t COLOR_NAME         = 0x9C9CA4;
static constexpr uint32_t COLOR_DEVICE       = 0x6C6C74;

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

    // Line outputs, left wall (OUT 1 is the lower socket)
    createJack(parent, AUDIO_OUT1,
               SIDE_BAR_X, g::OUT1_Y - SIDE_BAR_H / 2, SIDE_BAR_W, SIDE_BAR_H,
               SIDE_LBL_X, g::OUT1_Y, SIDE_LBL_W, "OUT 1", LV_DIR_RIGHT);
    createJack(parent, AUDIO_OUT2,
               SIDE_BAR_X, g::OUT2_Y - SIDE_BAR_H / 2, SIDE_BAR_W, SIDE_BAR_H,
               SIDE_LBL_X, g::OUT2_Y, SIDE_LBL_W, "OUT 2", LV_DIR_RIGHT);

    // Top wall, left to right as seen from the front
    const struct { JackId id; int32_t cx; const char* name; } top[] = {
        { AUDIO_IN1, g::IN1_X,      "IN 1" },
        { AUDIO_IN2, g::IN2_X,      "IN 2" },
        { USB,       g::USB_X,      "USB-C" },
        { MIDI_IN,   g::MIDI_IN_X,  "MIDI IN" },
        { MIDI_OUT,  g::MIDI_OUT_X, "MIDI OUT" },
    };
    for (const auto& t : top) {
        createJack(parent, t.id, t.cx - TOP_BAR_W / 2, TOP_BAR_Y, TOP_BAR_W, TOP_BAR_H,
                   t.cx - TOP_LBL_W / 2, TOP_LBL_Y, TOP_LBL_W, t.name, LV_DIR_BOTTOM);
    }

    // Click anywhere on screen closes all open dropdowns
    lv_obj_add_flag(parent, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(parent, this);
    lv_obj_add_event_cb(parent, onScreenClicked, LV_EVENT_CLICKED, this);
}

/* ── Single jack creation ────────────────────────────────────────────── */

void EmuJackPanel::createJack(lv_obj_t* parent, JackId id,
                               int32_t barX, int32_t barY, int32_t barW, int32_t barH,
                               int32_t lblX, int32_t lblY, int32_t lblW,
                               const char* name, lv_dir_t dropdownDir)
{
    Jack& jack = jacks_[id];
    jack.id = id;
    jack.vertical = (id == AUDIO_OUT1 || id == AUDIO_OUT2);
    bool rotatedLabel = jack.vertical;
    bool isAudio = (id <= AUDIO_IN2);

    // --- Bar (thick line on device edge) ---
    jack.bar = lv_obj_create(parent);
    lv_obj_set_pos(jack.bar, barX, barY);
    lv_obj_set_size(jack.bar, barW, barH);
    lv_obj_set_style_radius(jack.bar, 4, 0);
    lv_obj_set_style_border_width(jack.bar, 0, 0);
    lv_obj_set_style_pad_all(jack.bar, 0, 0);
    lv_obj_remove_flag(jack.bar, LV_OBJ_FLAG_SCROLLABLE);

    applyBarStyle(jack);

    // All jacks are clickable
    lv_obj_add_flag(jack.bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(jack.bar, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_group_remove_obj(jack.bar);
    lv_obj_set_user_data(jack.bar, this);
    lv_obj_add_event_cb(jack.bar, onBarClicked, LV_EVENT_CLICKED, (void*)(intptr_t)id);
    lv_obj_set_style_bg_opa(jack.bar, LV_OPA_80, LV_STATE_PRESSED);

    // --- VU meter bars inside the jack bar (only for audio jacks) ---
    if (isAudio) {
        if (jack.vertical) {
            // Vertical bar: two VU channels side-by-side, growing upward
            int32_t chW = (barW - 2) / 2;

            jack.vuBarL = lv_obj_create(jack.bar);
            lv_obj_set_style_radius(jack.vuBarL, 0, 0);
            lv_obj_set_style_border_width(jack.vuBarL, 0, 0);
            lv_obj_set_style_bg_color(jack.vuBarL, lv_color_hex(0x00FF00), 0);
            lv_obj_set_style_bg_opa(jack.vuBarL, LV_OPA_COVER, 0);
            lv_obj_set_style_pad_all(jack.vuBarL, 0, 0);
            lv_obj_set_size(jack.vuBarL, chW, 0);
            lv_obj_set_pos(jack.vuBarL, 1, barH - 1);
            lv_obj_remove_flag(jack.vuBarL, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(jack.vuBarL, LV_OBJ_FLAG_HIDDEN);

            jack.vuBarR = lv_obj_create(jack.bar);
            lv_obj_set_style_radius(jack.vuBarR, 0, 0);
            lv_obj_set_style_border_width(jack.vuBarR, 0, 0);
            lv_obj_set_style_bg_color(jack.vuBarR, lv_color_hex(0x00FF00), 0);
            lv_obj_set_style_bg_opa(jack.vuBarR, LV_OPA_COVER, 0);
            lv_obj_set_style_pad_all(jack.vuBarR, 0, 0);
            lv_obj_set_size(jack.vuBarR, chW, 0);
            lv_obj_set_pos(jack.vuBarR, 1 + chW, barH - 1);
            lv_obj_remove_flag(jack.vuBarR, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(jack.vuBarR, LV_OBJ_FLAG_HIDDEN);
        } else {
            // Horizontal bar: two VU channels stacked (top=L, bottom=R), growing rightward
            int32_t chH = (barH - 2) / 2;

            jack.vuBarL = lv_obj_create(jack.bar);
            lv_obj_set_style_radius(jack.vuBarL, 0, 0);
            lv_obj_set_style_border_width(jack.vuBarL, 0, 0);
            lv_obj_set_style_bg_color(jack.vuBarL, lv_color_hex(0x00FF00), 0);
            lv_obj_set_style_bg_opa(jack.vuBarL, LV_OPA_COVER, 0);
            lv_obj_set_style_pad_all(jack.vuBarL, 0, 0);
            lv_obj_set_size(jack.vuBarL, 0, chH);
            lv_obj_set_pos(jack.vuBarL, 1, 1);
            lv_obj_remove_flag(jack.vuBarL, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(jack.vuBarL, LV_OBJ_FLAG_HIDDEN);

            jack.vuBarR = lv_obj_create(jack.bar);
            lv_obj_set_style_radius(jack.vuBarR, 0, 0);
            lv_obj_set_style_border_width(jack.vuBarR, 0, 0);
            lv_obj_set_style_bg_color(jack.vuBarR, lv_color_hex(0x00FF00), 0);
            lv_obj_set_style_bg_opa(jack.vuBarR, LV_OPA_COVER, 0);
            lv_obj_set_style_pad_all(jack.vuBarR, 0, 0);
            lv_obj_set_size(jack.vuBarR, 0, chH);
            lv_obj_set_pos(jack.vuBarR, 1, 1 + chH);
            lv_obj_remove_flag(jack.vuBarR, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(jack.vuBarR, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // --- Labels: the socket's name, and under it (beside a side socket) the
    // device picked for it ---
    auto makeLabel = [&](int32_t y, const char* text, uint32_t color) {
        lv_obj_t* l = lv_label_create(parent);
        lv_label_set_text(l, text);
        lv_obj_set_pos(l, lblX, y);
        lv_obj_set_width(l, lblW);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_10, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
        lv_obj_set_style_text_align(l, jack.vertical ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_remove_flag(l, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
        return l;
    };
    // Side: name above the centre line, device below. Top: name, then device.
    makeLabel(lblY - 13, name, COLOR_NAME);
    jack.label = makeLabel(jack.vertical ? lblY + 1 : lblY, "", COLOR_DEVICE);
    if (jack.vertical) {
        // two lines beside the socket, the rest behind dots
        lv_obj_set_height(jack.label, 2 * lv_font_get_line_height(&lv_font_montserrat_10) + 1);
        lv_label_set_long_mode(jack.label, LV_LABEL_LONG_DOT);
    } else {
        lv_label_set_long_mode(jack.label, LV_LABEL_LONG_SCROLL_CIRCULAR);
    }

    // --- Dropdown (all jacks are clickable) ---
    // Above the body on the top layer; a body built on a screen never shown
    // (--lcd) keeps its dropdowns there too, off the LCD's top layer.
    lv_obj_t* scr = lv_obj_get_screen(parent);
    jack.dropdown = lv_dropdown_create(scr == lv_screen_active() ? lv_layer_top() : scr);
    lv_dropdown_set_text(jack.dropdown, nullptr);
    lv_dropdown_set_options(jack.dropdown, "(None)");
    lv_obj_set_style_text_font(jack.dropdown, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_font(jack.dropdown, &lv_font_montserrat_10, LV_PART_INDICATOR);
    lv_obj_set_size(jack.dropdown, DROPDOWN_W, 24);
    lv_obj_set_style_pad_all(jack.dropdown, 4, 0);
    lv_obj_set_style_bg_color(jack.dropdown, lv_color_hex(0x2A2A2A), 0);
    lv_obj_set_style_bg_opa(jack.dropdown, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(jack.dropdown, lv_color_hex(0xDDDDDD), 0);
    lv_obj_set_style_border_color(jack.dropdown, lv_color_hex(0x555555), 0);
    lv_obj_set_style_border_width(jack.dropdown, 1, 0);
    lv_obj_set_style_radius(jack.dropdown, 4, 0);

    lv_obj_remove_flag(jack.dropdown, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_group_remove_obj(jack.dropdown);

    lv_dropdown_set_dir(jack.dropdown, dropdownDir);

    // Position dropdown near the bar
    switch (dropdownDir) {
    case LV_DIR_BOTTOM:
        // under its tab, kept inside the window
        lv_obj_set_pos(jack.dropdown, LV_CLAMP(4, barX + barW / 2 - DROPDOWN_W / 2,
                                               g::WIN_W - DROPDOWN_W - 4), barY + barH + 2);
        break;
    case LV_DIR_RIGHT:
        lv_obj_set_pos(jack.dropdown, barX + barW + 4, barY);
        break;
    case LV_DIR_LEFT:
        lv_obj_set_pos(jack.dropdown, barX - 204, barY);
        break;
    default:
        lv_obj_set_pos(jack.dropdown, barX, barY + barH + 2);
        break;
    }

    // Hidden by default
    lv_obj_add_flag(jack.dropdown, LV_OBJ_FLAG_HIDDEN);

    lv_obj_set_user_data(jack.dropdown, this);
    lv_obj_add_event_cb(jack.dropdown, onDropdownChanged,
                        LV_EVENT_VALUE_CHANGED, (void*)(intptr_t)id);
    lv_obj_add_event_cb(jack.dropdown, onDropdownListCreated,
                        LV_EVENT_READY, (void*)(intptr_t)id);
}

/* ── Bar styling ─────────────────────────────────────────────────────── */

void EmuJackPanel::applyBarStyle(Jack& jack)
{
    bool isAudio = (jack.id <= AUDIO_IN2);

    if (jack.connected && isAudio) {
        // Connected audio jack: dark background, VU bars will render the level
        lv_obj_set_style_bg_color(jack.bar, lv_color_hex(COLOR_VU_BG), 0);
        lv_obj_set_style_bg_opa(jack.bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(jack.bar, 1, 0);
        lv_obj_set_style_border_color(jack.bar, lv_color_hex(COLOR_CONNECTED), 0);
        lv_obj_set_style_shadow_width(jack.bar, 8, 0);
        lv_obj_set_style_shadow_spread(jack.bar, 1, 0);
        lv_obj_set_style_shadow_color(jack.bar, lv_color_hex(COLOR_CONNECTED), 0);
        lv_obj_set_style_shadow_opa(jack.bar, LV_OPA_40, 0);

        // Show VU bars
        if (jack.vuBarL) lv_obj_clear_flag(jack.vuBarL, LV_OBJ_FLAG_HIDDEN);
        if (jack.vuBarR) lv_obj_clear_flag(jack.vuBarR, LV_OBJ_FLAG_HIDDEN);
    } else {
        uint32_t color;
        if (jack.connected) {
            if (jack.id == MIDI_IN || jack.id == MIDI_OUT) color = COLOR_MIDI_CONN;
            else if (jack.id == USB) color = COLOR_USB_CONN;
            else color = COLOR_CONNECTED;
        } else {
            color = COLOR_DISCONNECTED;
        }

        lv_obj_set_style_bg_color(jack.bar, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(jack.bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(jack.bar, 0, 0);

        if (jack.connected) {
            lv_obj_set_style_shadow_width(jack.bar, 12, 0);
            lv_obj_set_style_shadow_spread(jack.bar, 2, 0);
            lv_obj_set_style_shadow_color(jack.bar, lv_color_hex(color), 0);
            lv_obj_set_style_shadow_opa(jack.bar, LV_OPA_60, 0);
        } else {
            lv_obj_set_style_shadow_width(jack.bar, 0, 0);
            lv_obj_set_style_shadow_opa(jack.bar, LV_OPA_TRANSP, 0);
        }

        // Hide VU bars for disconnected or MIDI jacks
        if (jack.vuBarL) lv_obj_add_flag(jack.vuBarL, LV_OBJ_FLAG_HIDDEN);
        if (jack.vuBarR) lv_obj_add_flag(jack.vuBarR, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ── VU meter bar update ─────────────────────────────────────────────── */

void EmuJackPanel::updateVuBars(Jack& jack)
{
    if (!jack.connected || !jack.vuBarL || !jack.vuBarR) return;

    int32_t barW = lv_obj_get_width(jack.bar);
    int32_t barH = lv_obj_get_height(jack.bar);

    if (jack.vertical) {
        // Vertical: bars grow upward from bottom
        int32_t maxH = barH - 2;
        int32_t hL = levelToPercent(jack.levelL, maxH);
        int32_t hR = levelToPercent(jack.levelR, maxH);

        float pctL = (maxH > 0) ? (float)hL / (float)maxH : 0;
        float pctR = (maxH > 0) ? (float)hR / (float)maxH : 0;

        lv_obj_set_height(jack.vuBarL, hL);
        lv_obj_set_y(jack.vuBarL, 1 + (maxH - hL));
        lv_obj_set_style_bg_color(jack.vuBarL, vuColor(pctL), 0);

        lv_obj_set_height(jack.vuBarR, hR);
        lv_obj_set_y(jack.vuBarR, 1 + (maxH - hR));
        lv_obj_set_style_bg_color(jack.vuBarR, vuColor(pctR), 0);
    } else {
        // Horizontal: bars grow rightward from left
        int32_t maxW = barW - 2;
        int32_t wL = levelToPercent(jack.levelL, maxW);
        int32_t wR = levelToPercent(jack.levelR, maxW);

        float pctL = (maxW > 0) ? (float)wL / (float)maxW : 0;
        float pctR = (maxW > 0) ? (float)wR / (float)maxW : 0;

        lv_obj_set_width(jack.vuBarL, wL);
        lv_obj_set_style_bg_color(jack.vuBarL, vuColor(pctL), 0);

        lv_obj_set_width(jack.vuBarR, wR);
        lv_obj_set_style_bg_color(jack.vuBarR, vuColor(pctR), 0);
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
    jacks_[id].connected = connected;
    applyBarStyle(jacks_[id]);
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
    // Update VU bars for connected audio jacks
    for (int i = 0; i <= AUDIO_IN2; i++) {
        if (jacks_[i].connected) {
            updateVuBars(jacks_[i]);
        }
    }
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

    // Only close if the click target is the screen itself (not a jack bar)
    if (target == self->parent_) {
        self->closeAllDropdowns();
    }
}

void EmuJackPanel::onBarClicked(lv_event_t* e)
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
