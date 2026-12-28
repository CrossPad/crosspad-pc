/**
 * @file    wasm_bridge.cpp
 * @brief   The browser twin's side door: what the page feeds in and what it
 *          reads out (the LCD, as RGBA).
 *
 * Two ways in:
 *
 *  · Lockstep (the live twin of a real CrossPad): the board's frames and its
 *    TWIN_STATE replies, handed to src/twin/Lockstep.cpp.
 *
 *  · Loose (the standalone emulator, or a board without twin_mirror): pads,
 *    encoder, touches and the power button as the page saw them, applied
 *    through the same read callbacks on LVGL's own read timer.
 *
 * Replaces RemoteControl in the Emscripten build (no TCP in a browser); the
 * LVGL task still calls remote::process_pending() every loop, which is where
 * the queued input is applied — on the LVGL task, never from a JS call, so a
 * pad press that wakes another task can switch fibers safely.
 */
#include <emscripten.h>
#include <SDL.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <string>

#include "lvgl/lvgl.h"
#include "hal/hal.h"
#include "twin/Lockstep.hpp"
#include "crosspad-gui/twin/twin_state.h"
#include "board/twin_board.h"
#include "remote/RemoteControl.hpp"
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/pad/PadLedController.hpp"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/components/app_orchestrator.h"
#include "crosspad-gui/components/touch_gesture.h"
#include "crosspad-gui/platform/touchpad_interaction.h"

#include "crosspad_app.hpp"
#if __has_include("crosspad-gui/components/ui_probe.h")   // the GUI map's probe, in crosspad-gui 2.5.0 and later
#include "crosspad-gui/components/ui_probe.h"
#define TWIN_UI_TREE 1
#endif

// The asset loader resolves its folder in a static constructor, long before
// main(): point it at the preloaded /assets (CrossPad.data) ahead of those.
__attribute__((constructor(101))) static void wasm_env() { setenv("CROSSPAD_ASSETS", "/assets", 1); }

extern "C" void wasm_io_service(void);

/* The board's navigation encoder, as the apps name it (display.h there), and
 * the group it rests on when no screen has handed it one. */
extern "C" { lv_indev_t* indev_encoderTop = nullptr; }
lv_group_t* encoderTop_group = nullptr;

namespace {

/* Where the LCD sits on the display: at the origin with --lcd (the twin),
 * inside the device body otherwise (crosspad.html). */
int32_t lcd_x() { return crosspad_app_lcd_only() ? 0 : Stm32EmuWindow::LCD_X; }
int32_t lcd_y() { return crosspad_app_lcd_only() ? 0 : Stm32EmuWindow::LCD_Y; }

lv_display_t* s_disp = nullptr;
lv_indev_t* s_ptr = nullptr;     // the touch panel (SDL's mouse indev)
lv_indev_t* s_enc = nullptr;     // the navigation encoder (SDL's wheel indev)
uint32_t s_frame = 0;
uint8_t s_rgba[Stm32EmuWindow::LCD_W * Stm32EmuWindow::LCD_H * 4];

void on_refr_ready(lv_event_t*) { ++s_frame; }

/* ── the indevs ─────────────────────────────────────────────────────────
 * The pointer's chain, outermost first: +LCD offset → the board's swipe
 * recogniser (touch_gesture, which judges in LCD pixels: its top band is an
 * absolute y) → the board's samples while in lockstep (Lockstep.cpp) → loose_ptr
 * (the page's touches, or SDL's mouse). */
lv_indev_read_cb_t s_ptrSdl = nullptr, s_ptrGesture = nullptr, s_encSdl = nullptr;

struct Touch { bool down; int32_t x, y; };
std::deque<Touch> s_looseTouch;        // one state per read, the last one held
Touch s_looseCur{false, 0, 0};
bool s_looseHeld = false;              // a loose contact is down (SDL's mouse is ignored)
int32_t s_looseDiff = 0;
std::deque<bool> s_looseBtn;
bool s_looseBtnCur = false;

void loose_ptr(lv_indev_t* indev, lv_indev_data_t* d) {
    if (!s_looseTouch.empty()) { s_looseCur = s_looseTouch.front(); s_looseTouch.pop_front(); s_looseHeld = true; }
    if (s_looseHeld) {
        d->state = s_looseCur.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        d->point.x = s_looseCur.x; d->point.y = s_looseCur.y;
        if (!s_looseCur.down && s_looseTouch.empty()) s_looseHeld = false;
        return;
    }
    if (s_ptrSdl) s_ptrSdl(indev, d);
    d->point.x -= lcd_x(); d->point.y -= lcd_y();
}
void ptr_outer(lv_indev_t* indev, lv_indev_data_t* d) {
    if (s_ptrGesture) s_ptrGesture(indev, d); else loose_ptr(indev, d);
    d->point.x += lcd_x(); d->point.y += lcd_y();
}
void loose_enc(lv_indev_t* indev, lv_indev_data_t* d) {
    if (s_encSdl) s_encSdl(indev, d);
    d->enc_diff = (int16_t)(d->enc_diff + s_looseDiff); s_looseDiff = 0;
    if (!s_looseBtn.empty()) { s_looseBtnCur = s_looseBtn.front(); s_looseBtn.pop_front(); }
    if (s_looseBtnCur) d->state = LV_INDEV_STATE_PRESSED;
}

/* ── loose input (the page's own) ─────────────────────────────────────── */
enum Kind { PAD, ENC, ENC_PRESS, TOUCH, POWER, SYNC };
struct Input { Kind kind; int a, b, c; std::string s; };
std::deque<Input> s_queue;

void apply_loose(const Input& in) {
    switch (in.kind) {
    case PAD:
        if (in.b > 0) crosspad::getPadManager().handlePadPress(in.a, in.b);
        else          twin::padRelease(in.a);
        break;
    case ENC:       s_looseDiff += in.a; break;
    case ENC_PRESS: s_looseBtn.push_back(in.a != 0); break;
    case TOUCH:     // st 1 press, 2 drag, 0 release — LCD pixels
        s_looseTouch.push_back(Touch{in.a != 0, in.b, in.c});
        break;
    case POWER:
        if (in.a) crosspad_gui::powerButtonPress();
        else      crosspad_gui::powerButtonRelease();
        break;
    case SYNC:
        twin::openApp(in.s, in.a);
        break;
    }
}

} // namespace

namespace remote {
bool start(lv_display_t* disp) {
    s_disp = disp;
    lv_display_add_event_cb(disp, on_refr_ready, LV_EVENT_REFR_READY, nullptr);

    s_ptr = sdl_hal_get_mouse();
    s_enc = sdl_hal_get_encoder();
    indev_encoderTop = s_enc;
    encoderTop_group = lv_group_create();
    twin_board_attach();
    if (s_ptr) { s_ptrSdl = lv_indev_get_read_cb(s_ptr); lv_indev_set_read_cb(s_ptr, loose_ptr); }
    if (s_enc) { s_encSdl = lv_indev_get_read_cb(s_enc); lv_indev_set_read_cb(s_enc, loose_enc); }
    twin::attach(s_ptr, s_enc);
    if (s_ptr) {
        // as display.h wires indev_touchpad on the board
        lv_indev_add_event_cb(s_ptr, crosspad_gui::gui_touchpad_event_cb, LV_EVENT_ALL, nullptr);
        crosspad_gui::touch_gesture_attach(s_ptr);
        s_ptrGesture = lv_indev_get_read_cb(s_ptr);
        lv_indev_set_read_cb(s_ptr, ptr_outer);
    }
    return true;
}
void stop() {}
void process_pending() {
    wasm_io_service();   // MIDI in, helper services, the audio clock (web_io.cpp)

    if (twin::poll()) {   // the board's inputs count, not the page's
        s_looseTouch.clear(); s_looseHeld = false; s_looseBtn.clear(); s_looseBtnCur = false; s_looseDiff = 0;
    } else {
        while (!s_queue.empty()) {
            const Input in = s_queue.front();
            s_queue.pop_front();
            apply_loose(in);
        }
        // SDL's pointer is read when SDL has an event of its own, not on a timer:
        // input from the page (the embed, a test) is read here, one state per pass, as long as
        // a touch is down or queued, the knob has turned or its button has a change pending
        if (s_ptr && (s_looseHeld || !s_looseTouch.empty())) lv_indev_read(s_ptr);
        if (s_enc && (s_looseDiff || !s_looseBtn.empty())) lv_indev_read(s_enc);
    }
}
void set_kit_loader(void (*)(int), bool (*)()) {}
} // namespace remote

extern "C" time_t __real_time(time_t* t);
extern "C" time_t __wrap_time(time_t* t) {
    time_t v;
    if (!twin::boardTime(&v)) v = __real_time(nullptr);
    if (t) *t = v;
    return v;
}

extern "C" {

/** The pad LEDs, 16 × RGB and then the strip's brightness (0..255), as the firmware's
 *  PadLedController drives them -- what the board's LED_STATE reports and its pads show
 *  (not PadManager's colour, which a pad keeps while it is dark); valid until the next call. */
EMSCRIPTEN_KEEPALIVE const uint8_t* wasm_pad_colors() {
    static uint8_t rgb[16 * 3 + 1];
    auto& leds = crosspad::getPadLedController();
    for (uint8_t i = 0; i < 16; ++i) {
        const crosspad::RgbColor c = leds.getPadColor(i);
        rgb[i * 3] = c.R; rgb[i * 3 + 1] = c.G; rgb[i * 3 + 2] = c.B;
    }
    rgb[48] = (uint8_t)leds.getBrightness();
    return rgb;
}

/** Frames LVGL has finished so far — the page re-uploads the LCD when it moves. */
EMSCRIPTEN_KEEPALIVE uint32_t wasm_lcd_frame() { return s_frame; }

/** The LCD as 320×240 RGBA, top row first; valid until the next call. */
EMSCRIPTEN_KEEPALIVE uint8_t* wasm_lcd_rgba() {
    if (!s_disp) return nullptr;
    lv_draw_buf_t* buf = lv_display_get_buf_active(s_disp);
    if (!buf || !buf->data) return nullptr;
    const uint32_t stride = buf->header.stride;
    uint8_t* out = s_rgba;
    for (int y = 0; y < Stm32EmuWindow::LCD_H; ++y) {
        const uint8_t* row = buf->data + (size_t)(y + lcd_y()) * stride + lcd_x() * 4;
        for (int x = 0; x < Stm32EmuWindow::LCD_W; ++x, row += 4, out += 4) {
            out[0] = row[2]; out[1] = row[1]; out[2] = row[0]; out[3] = 255;   // BGRA → RGBA
        }
    }
    return s_rgba;
}

/** One board frame, F0 7D 1F 09 <kind> <tick 4x7> <payload> F7, at page time `at` (ms). */
EMSCRIPTEN_KEEPALIVE void wasm_twin_frame(const uint8_t* d, int len, double at) {
    (void)at;
    twin::frame(d, (size_t)len);
}
/** The board's TWIN_STATE reply, compared on the LVGL task. */
EMSCRIPTEN_KEEPALIVE void wasm_twin_check(const char* reply) { if (reply) twin::check(reply); }
/** The twin's settings stayed apart from the board's: the page should fetch them. */
EMSCRIPTEN_KEEPALIVE int wasm_twin_want_settings() { return twin::wantSettings() ? 1 : 0; }
/** The board's settings (TWIN_SETTINGS, assembled), loaded on the LVGL task. */
EMSCRIPTEN_KEEPALIVE void wasm_twin_settings(const char* text) { twin::settings(text ? text : ""); }

/** Lockstep on (the board's frames are arriving). */
EMSCRIPTEN_KEEPALIVE int wasm_twin_locked() { return twin::locked() ? 1 : 0; }

// What this twin can mirror: the protocol and the source id of what its screen is built
// from, in the board's TWIN_HELLO format; boardlink.js compares the two.
EMSCRIPTEN_KEEPALIVE const char* wasm_twin_hello() {
#if TWIN_HELLO
    static char s[64];
    snprintf(s, sizeof s, "proto=%d src=%s", twin_state::kProtocol, twin_source_id);
    return s;
#else
    return "proto=0 src=unknown";   // built from a firmware that predates TWIN_HELLO
#endif
}
/** The twin's own TWIN_STATE line. */
EMSCRIPTEN_KEEPALIVE const char* wasm_twin_state() {
    static std::string s;
    s = twin::state();
    return s.c_str();
}
/** Counters, as JSON. */
EMSCRIPTEN_KEEPALIVE const char* wasm_twin_stats() {
    static std::string s;
    s = twin::stats();
    return s.c_str();
}

/** A pad: velocity > 0 presses, 0 releases. */
EMSCRIPTEN_KEEPALIVE void wasm_pad(int pad, int velocity) {
    if (pad >= 0 && pad < 16) s_queue.push_back({PAD, pad, velocity, 0});
}
/** Encoder detents, in LVGL's enc_diff sense (the firmware's encoder indev). */
EMSCRIPTEN_KEEPALIVE void wasm_encoder(int diff) { if (diff) s_queue.push_back({ENC, diff, 0, 0}); }
EMSCRIPTEN_KEEPALIVE void wasm_encoder_press(int down) { s_queue.push_back({ENC_PRESS, down ? 1 : 0, 0, 0}); }
/** The touch panel, in LCD pixels: st 1 press, 2 drag, 0 release. */
EMSCRIPTEN_KEEPALIVE void wasm_touch(int st, int x, int y) { s_queue.push_back({TOUCH, st, x, y}); }
EMSCRIPTEN_KEEPALIVE void wasm_power(int down) { s_queue.push_back({POWER, down ? 1 : 0, 0, 0}); }
/** The page is done with this firmware and starts another in its place: SDL gives back the
 *  canvas's and the window's events, and after abort() the runtime drops every timer the tasks
 *  still have. It throws into the page; nothing here is to be called after it. */
EMSCRIPTEN_KEEPALIVE void wasm_stop() {
    SDL_Quit();
    std::abort();
}
/** Follow the board: its running app ("-" = launcher) and launcher style (-1 = unknown). */
EMSCRIPTEN_KEEPALIVE void wasm_ui_sync(const char* app, int launcher) {
    s_queue.push_back({SYNC, launcher, 0, 0, app ? app : "-"});
}
/** The apps this build has, by the names wasm_ui_sync takes, one per line in the
 *  launcher's order (the embed's app menu: crosspad-web-twin embed/). */
EMSCRIPTEN_KEEPALIVE const char* wasm_ui_apps() {
    static std::string out;
    out.clear();
    for (const auto& a : crosspad_gui::AppOrchestrator::getInstance().getApps())
        if (a && a->getName() && *a->getName()) { out += a->getName(); out += '\n'; }
    return out.c_str();
}
#ifdef TWIN_UI_TREE
/** The widgets on the LCD as JSON (crosspad_gui::ui_tree_json), for the GUI map. Laid out
 *  first: a screen shown a moment ago has not had its pass yet. Valid until the next call. */
EMSCRIPTEN_KEEPALIVE const char* wasm_ui_tree() {
    static crosspad_gui::UiNode nodes[512];
    static std::string out;
    lv_obj_update_layout(lv_screen_active());
    lv_obj_update_layout(lv_layer_top());
    const uint16_t n = crosspad_gui::ui_tree_probe(nodes, 512);
    out.clear();
    crosspad_gui::ui_tree_json(nodes, n, twin::appName().c_str(), out);
    return out.c_str();
}
#endif
/** The twin's running app ("-" on the launcher). */
EMSCRIPTEN_KEEPALIVE const char* wasm_ui_app() {
    static std::string name;
    name = twin::appName();
    return name.c_str();
}

} // extern "C"
