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
static constexpr int32_t FLAG_W = 72, FLAG_Y = 6;
// Left wall: the same under the cable, before the plug's barrel
static constexpr int32_t SIDE_TEXT_X = 8, SIDE_TEXT_W = 74, SIDE_TEXT_DY = 13;

static constexpr int32_t HIT_W = 72;             // a socket's click area, across its cable
static constexpr int32_t PLUG_TRAVEL = 18;       // how far out a cable starts when it goes in

// The list of devices: its width, how near the window's edge it comes, a row,
// the column of the tick, and the space before the detail
static constexpr int32_t LIST_MIN_W = 220, LIST_MAX_W = 440, WINDOW_GAP = 8;
static constexpr int32_t ROW_H = 28, ROW_PAD = 8, TICK_W = 20, DETAIL_GAP = 18;

// Colors
static constexpr uint32_t COLOR_NAME       = 0xB4B4BC;
static constexpr uint32_t COLOR_NAME_OFF   = 0x85858D;
static constexpr uint32_t COLOR_DEVICE     = 0x85858D;
static constexpr uint32_t COLOR_GHOST      = 0x8A8A94;
static constexpr uint32_t COLOR_LIST       = 0x1F1F24;
static constexpr uint32_t COLOR_LIST_EDGE  = 0x44444D;
static constexpr uint32_t COLOR_ROW_HOVER  = 0x34343C;
static constexpr uint32_t COLOR_ROW_TEXT   = 0xD8D8DE;
static constexpr uint32_t COLOR_ACCENT     = 0x00FF88;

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
        // left wall (OUT 1/2 is the lower jack, as on the case)
        { AUDIO_OUT1, g::OUT1_Y,     "OUT 1/2",   CABLE(out1),     ghostSide },
        { AUDIO_OUT2, g::OUT2_Y,     "OUT 3/4",   CABLE(out2),     ghostSide },
        { I2C,        g::I2C_Y,      "I2C",      nullptr,         ghostI2c },
        { USB2,       g::USB2_Y,     "USB-C 2",  CABLE(usb2),     ghostUsb2 },
        // top wall, left to right as seen from the front
        { AUDIO_IN1,  g::IN1_X,      "IN 1/2",   CABLE(in1),      ghostJack },
        { AUDIO_IN2,  g::IN2_X,      "IN 3/4",   CABLE(in2),      ghostJack },
        { USB,        g::USB_X,      "USB-C",    CABLE(usb),      ghostUsb },
        { MIDI_IN,    g::MIDI_IN_X,  "MIDI IN",  CABLE(midi_in),  ghostJack },
        { MIDI_OUT,   g::MIDI_OUT_X, "MIDI OUT", CABLE(midi_out), ghostJack },
    };
#undef CABLE
    for (const auto& j : jacks) createJack(parent, j.id, j.at, j.name, j.cable, j.ghost);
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
    jack.at = at;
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
        jack.flag = box(parent, at - FLAG_W / 2, FLAG_Y, FLAG_W, 0, 0x26262B, 3);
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
    lv_label_set_long_mode(jack.label, LV_LABEL_LONG_DOT);
    setDeviceName(id, "");

    if (id <= USB) createHitArea(jack, parent, at);
    applyConnected(jack);
}

/* What takes the mouse: the cable's whole length. */
void EmuJackPanel::createHitArea(Jack& jack, lv_obj_t* parent, int32_t at)
{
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
    lv_obj_add_event_cb(jack.hit, onJackClicked, LV_EVENT_CLICKED, (void*)(intptr_t)jack.id);
    // the outline answers the mouse: something goes in here
    auto hover = [](lv_event_t* e) {
        auto* ghost = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
        lv_obj_set_style_image_opa(ghost, lv_event_get_code(e) == LV_EVENT_HOVER_OVER ? LV_OPA_COVER : LV_OPA_40, 0);
    };
    lv_obj_add_event_cb(jack.hit, hover, LV_EVENT_HOVER_OVER, jack.ghost);
    lv_obj_add_event_cb(jack.hit, hover, LV_EVENT_HOVER_LEAVE, jack.ghost);
}

void EmuJackPanel::showUsbOnly()
{
    usbOnly_ = true;
    for (Jack& jack : jacks_) {
        if (jack.id == USB) continue;
        for (lv_obj_t* o : {jack.cable, jack.ghost, jack.flag, jack.name, jack.label})
            if (o) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ── In or out ───────────────────────────────────────────────────────── */

void EmuJackPanel::applyConnected(Jack& jack)
{
    if (usbOnly_ && jack.id != USB) return;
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
    if (!jack.label) return;
    const std::string shown = id == MIDI_IN || id == MIDI_OUT ? split(id, name).name : name;
    lv_label_set_text(jack.label, shown.c_str());

    // one line or two, the rest behind dots; the flag is as high as its text
    const lv_font_t* font = &lv_font_montserrat_10;
    const int32_t line = lv_font_get_line_height(font);
    lv_point_t size = { 0, 0 };
    if (!shown.empty())
        lv_text_get_size(&size, shown.c_str(), font, 0, 0, lv_obj_get_style_width(jack.label, LV_PART_MAIN), LV_TEXT_FLAG_NONE);
    const int32_t h = LV_MIN(size.y, 2 * line);
    lv_obj_set_height(jack.label, LV_MAX(h, 1));
    if (jack.flag) lv_obj_set_height(jack.flag, line + h + (h ? 6 : 4));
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

/* A name in two: what the device is called, and what tells it from its like.
 * "HD-Audio Generic (HDMI 1)" ends with its output; an ALSA MIDI port reads
 * "Client:Port 32:0", the port's name mostly beginning with the client's. */
EmuJackPanel::Device EmuJackPanel::split(JackId id, const std::string& name)
{
    if (id == MIDI_IN || id == MIDI_OUT) {
        Device d{name, {}};
        const size_t sp = name.rfind(' ');
        if (sp != std::string::npos && sp + 1 < name.size()
            && name.find(':', sp) != std::string::npos
            && name.find_first_not_of("0123456789:", sp + 1) == std::string::npos) {
            d = { name.substr(0, sp), name.substr(sp + 1) };
        }
        const size_t colon = d.name.find(':');
        if (colon != std::string::npos && d.name.compare(colon + 1, colon, d.name, 0, colon) == 0)
            d.name.erase(0, colon + 1);
        return d;
    }
    if (name.size() < 4 || name.back() != ')') return {name, {}};
    int depth = 0;
    for (size_t i = name.size(); i-- > 0;) {
        if (name[i] == ')') ++depth;
        else if (name[i] == '(' && --depth == 0) {
            if (i < 2 || name[i - 1] != ' ' || name.size() - i > 26) break;
            return {name.substr(0, i - 1), name.substr(i + 1, name.size() - i - 2)};
        }
    }
    return {name, {}};
}

void EmuJackPanel::setDeviceList(JackId id,
                                  const std::vector<std::string>& devices,
                                  int currentIndex,
                                  const std::vector<std::string>& details)
{
    if (id < 0 || id >= JACK_COUNT) return;
    std::vector<Device> list;
    for (size_t i = 0; i < devices.size(); i++) {
        list.push_back(details.empty() ? split(id, devices[i])
                                       : Device{devices[i], i < details.size() ? details[i] : ""});
    }
    Jack& jack = jacks_[id];
    if (list == jack.devices && currentIndex == jack.current) return;
    jack.devices = std::move(list);
    jack.current = currentIndex;
    if (openJack_ == id) showList(id);   // it changed under the mouse
}

void EmuJackPanel::setOnListOpening(ListOpeningCb cb)
{
    listOpeningCb_ = std::move(cb);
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

/* ── The list of devices ─────────────────────────────────────────────── */

static int32_t textWidth(const std::string& text, const lv_font_t* font)
{
    lv_point_t size = { 0, 0 };
    lv_text_get_size(&size, text.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static lv_obj_t* rowText(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color)
{
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

void EmuJackPanel::openList(int jackId)
{
    closeList();
    if (listOpeningCb_) listOpeningCb_(jackId);
    showList(jackId);
}

void EmuJackPanel::showList(int jackId)
{
    closeList();
    Jack& jack = jacks_[jackId];
    if (jack.devices.empty()) return;
    openJack_ = jackId;

    // Everything outside the list closes it
    lv_obj_t* scr = lv_obj_get_screen(parent_);
    shield_ = lv_obj_create(scr == lv_screen_active() ? lv_layer_top() : scr);
    lv_obj_remove_style_all(shield_);
    lv_obj_set_size(shield_, g::WIN_W, g::WIN_H);
    lv_obj_add_flag(shield_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(shield_, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE));
    lv_obj_add_event_cb(shield_, onShieldClicked, LV_EVENT_CLICKED, this);

    const lv_font_t* nameFont = &lv_font_montserrat_12;
    const lv_font_t* smallFont = &lv_font_montserrat_10;
    int32_t names = 0, details = 0;
    for (const auto& d : jack.devices) {
        names = LV_MAX(names, textWidth(d.name, nameFont) + 2);
        if (!d.detail.empty()) details = LV_MAX(details, textWidth(d.detail, smallFont) + DETAIL_GAP);
    }
    constexpr int32_t EDGE = 5, HEAD_H = 24;
    const int32_t frame = 2 * (EDGE + ROW_PAD) + TICK_W + 4;
    const int32_t w = LV_CLAMP(LIST_MIN_W, names + details + frame, LIST_MAX_W);

    lv_obj_t* list = lv_obj_create(shield_);
    lv_obj_remove_style_all(list);
    lv_obj_set_style_bg_color(list, lv_color_hex(COLOR_LIST), 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(list, lv_color_hex(COLOR_LIST_EDGE), 0);
    lv_obj_set_style_border_width(list, 1, 0);
    lv_obj_set_style_radius(list, 9, 0);
    lv_obj_set_style_shadow_width(list, 28, 0);
    lv_obj_set_style_shadow_offset_y(list, 8, 0);
    lv_obj_set_style_shadow_color(list, lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(list, LV_OPA_60, 0);
    lv_obj_set_style_pad_all(list, EDGE - 1, 0);

    static const char* const kKind[] = { "audio output", "audio output", "audio input", "audio input",
                                         "MIDI output", "MIDI input", "serial port" };
    lv_obj_t* head = rowText(list, lv_label_get_text(jack.name), smallFont, COLOR_NAME);
    lv_obj_set_pos(head, ROW_PAD, 5);
    lv_obj_t* kind = rowText(list, kKind[jackId], smallFont, COLOR_DEVICE);
    lv_obj_align(kind, LV_ALIGN_TOP_RIGHT, -ROW_PAD, 5);

    // The rows, scrolled when the window is too low for them
    const int32_t rowW = w - 2 * EDGE;
    const int32_t top = jack.side ? jack.at - 20 : g::BODY_Y + 6;
    const int32_t all = (int32_t)jack.devices.size() * ROW_H;
    const int32_t rowsH = LV_MIN(all, g::WIN_H - WINDOW_GAP - HEAD_H - 2 * EDGE - (jack.side ? WINDOW_GAP : top));
    const int32_t h = rowsH + HEAD_H + 2 * EDGE;
    lv_obj_set_size(list, w, h);
    lv_obj_set_pos(list, jack.side ? g::BODY_X + 6
                                   : LV_CLAMP(WINDOW_GAP, jack.at - w / 2, g::WIN_W - WINDOW_GAP - w),
                   LV_MIN(top, g::WIN_H - WINDOW_GAP - h));
    lv_obj_t* rows = lv_obj_create(list);
    lv_obj_remove_style_all(rows);
    lv_obj_set_pos(rows, 0, HEAD_H);
    lv_obj_set_size(rows, rowW, rowsH);
    lv_obj_set_scroll_dir(rows, all > rowsH ? LV_DIR_VER : LV_DIR_NONE);

    for (size_t i = 0; i < jack.devices.size(); i++) {
        const Device& d = jack.devices[i];
        const bool current = (int)i == jack.current;
        lv_obj_t* row = box(rows, 0, (int32_t)i * ROW_H, rowW, ROW_H, COLOR_ROW_HOVER, 6);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_HOVERED);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICK_FOCUSABLE);
        lv_obj_set_user_data(row, this);
        lv_obj_add_event_cb(row, onRowClicked, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        if (current) {
            lv_obj_t* tick = rowText(row, LV_SYMBOL_OK, smallFont, COLOR_ACCENT);
            lv_obj_align(tick, LV_ALIGN_LEFT_MID, ROW_PAD - 1, 0);
        }
        const int32_t detailW = d.detail.empty() ? 0 : textWidth(d.detail, smallFont) + DETAIL_GAP;
        lv_obj_t* name = rowText(row, i == 0 && d.name == "(None)" ? "Nothing connected" : d.name.c_str(), nameFont,
                                 current ? 0xFFFFFF : i == 0 ? COLOR_NAME_OFF : COLOR_ROW_TEXT);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_size(name, rowW - 2 * ROW_PAD - TICK_W - detailW, lv_font_get_line_height(nameFont));
        lv_obj_align(name, LV_ALIGN_LEFT_MID, ROW_PAD + TICK_W, 0);
        if (detailW) {
            lv_obj_t* detail = rowText(row, d.detail.c_str(), smallFont, COLOR_DEVICE);
            lv_obj_align(detail, LV_ALIGN_RIGHT_MID, -ROW_PAD, 0);
        }
        if (current) lv_obj_scroll_to_view(row, LV_ANIM_OFF);
    }
    lv_obj_fade_in(list, 90, 0);
}

void EmuJackPanel::closeList()
{
    openJack_ = -1;
    if (!shield_) return;
    lv_obj_t* shield = shield_;
    shield_ = nullptr;
    lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);
    lv_obj_delete_async(shield);     // called from its own children's events
}

/* ── Event callbacks ─────────────────────────────────────────────────── */

void EmuJackPanel::onJackClicked(lv_event_t* e)
{
    auto* self = static_cast<EmuJackPanel*>(lv_obj_get_user_data(lv_event_get_target_obj(e)));
    if (self) self->openList((int)(intptr_t)lv_event_get_user_data(e));
}

/* Outside the list: close it, and when that was another socket, open its own. */
void EmuJackPanel::onShieldClicked(lv_event_t* e)
{
    auto* self = static_cast<EmuJackPanel*>(lv_event_get_user_data(e));
    lv_point_t p = { -1, -1 };
    if (lv_indev_t* indev = lv_indev_active()) lv_indev_get_point(indev, &p);
    const int was = self->openJack_;
    self->closeList();
    for (const Jack& jack : self->jacks_) {
        if (!jack.hit || jack.id == was) continue;
        lv_area_t a;
        lv_obj_get_coords(jack.hit, &a);
        if (p.x >= a.x1 && p.x <= a.x2 && p.y >= a.y1 && p.y <= a.y2) return self->openList(jack.id);
    }
}

void EmuJackPanel::onRowClicked(lv_event_t* e)
{
    auto* self = static_cast<EmuJackPanel*>(lv_obj_get_user_data(lv_event_get_target_obj(e)));
    const unsigned int picked = (unsigned int)(intptr_t)lv_event_get_user_data(e);
    if (!self || self->openJack_ < 0) return;
    const int jackId = self->openJack_;
    self->closeList();
    self->jacks_[jackId].current = (int)picked;
    printf("[JackPanel] Jack %d: selected device index %u\n", jackId, picked);
    if (self->deviceSelectedCb_) self->deviceSelectedCb_(jackId, picked);
}
