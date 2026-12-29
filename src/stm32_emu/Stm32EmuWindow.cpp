/**
 * @file Stm32EmuWindow.cpp
 * @brief CrossPad device front with embedded LCD — single LVGL window.
 *
 * The device's picture and moving parts are DeviceFront; here are the LCD
 * container, the keyboard capture button and the SDL input wiring.
 */

#include "Stm32EmuWindow.hpp"

#include <cstdio>
#include <cstdint>
#include <cstdlib>

#include <SDL2/SDL.h>
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad_app.hpp"
#include "midi/MidiDevices.hpp"
#include "pc_stubs/pc_platform.h"
#include "twin/Follow.hpp"
#include "twin/LiveView.hpp"

/* ── SDL event watcher (encoder + keyboard capture) ──────────────────── */

static int sdlEventWatcher(void* userdata, SDL_Event* event)
{
    auto* self = static_cast<Stm32EmuWindow*>(userdata);

    // Keyboard capture (pad playing via PC keyboard)
    if (event->type == SDL_KEYDOWN || event->type == SDL_KEYUP) {
        bool pressed = (event->type == SDL_KEYDOWN);
        bool isRepeat = (event->key.repeat != 0);
        // Cmd+Q, Cmd+W: the system's shortcuts, not pads
        if (pressed && (event->key.keysym.mod & KMOD_GUI)) return 0;
        if (self->getKeyboardCapture().handleKey(event->key.keysym.sym, pressed, isRepeat))
            return 0;  // consumed — don't pass to LVGL
    }

    if (twin_view::active()) return 1;   // the knob is the CrossPad's own

    // Encoder: mouse wheel + middle click. Right button: the power button.
    switch (event->type) {
        case SDL_MOUSEWHEEL:
            self->turnKnob(event->wheel.y);   // the turn itself is hal/encoder.cpp's
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (event->button.button == SDL_BUTTON_MIDDLE)
                self->handleEncoderPress(true);
            else if (event->button.button == SDL_BUTTON_RIGHT)
                self->getKeyboardCapture().power(true);
            break;
        case SDL_MOUSEBUTTONUP:
            if (event->button.button == SDL_BUTTON_MIDDLE)
                self->handleEncoderPress(false);
            else if (event->button.button == SDL_BUTTON_RIGHT)
                self->getKeyboardCapture().power(false);
            break;
    }
    return 1;
}

Stm32EmuWindow::~Stm32EmuWindow()
{
    SDL_DelEventWatch(sdlEventWatcher, this);
}

/* ── Layout constants ────────────────────────────────────────────────── */

// LCD container — geometry lives in the header (the remote server reads it too)
static constexpr int32_t LCD_W = Stm32EmuWindow::LCD_W;
static constexpr int32_t LCD_H = Stm32EmuWindow::LCD_H;
static constexpr int32_t LCD_X = Stm32EmuWindow::LCD_X;
static constexpr int32_t LCD_Y = Stm32EmuWindow::LCD_Y;

// Round the device
static constexpr uint32_t COLOR_BACKDROP = 0x17171A;

/* ── init ─────────────────────────────────────────────────────────────── */

lv_obj_t* Stm32EmuWindow::init(lv_obj_t* screen)
{
    screen_ = screen ? screen : lv_screen_active();

    lv_display_t* disp = lv_display_get_default();
    lv_sdl_window_set_title(disp, "CrossPad v" CROSSPAD_PC_VERSION);  // which build is running, at a glance

    buildLayout();

    // Initialize keyboard capture
    kbCapture_.init();

    // Register SDL event watcher for encoder + keyboard input
    SDL_AddEventWatch(sdlEventWatcher, this);

    // Ensure the LCD container (and its children like the embedded status bar)
    // is drawn above other screen children so it isn't occluded.
    if (!twin_view::active()) lv_obj_move_foreground(lcdContainer_);   // a view's strip dims it

    // LED + encoder visual polling timer (~30 fps)
    updateTimer_ = lv_timer_create(onUpdateTimer, 33, this);

    printf("[STM32 EMU] Device body initialized (%dx%d), LCD container %dx%d\n",
           WIN_W, WIN_H, LCD_W, LCD_H);

    return lcdContainer_;
}

/* ── Layout ───────────────────────────────────────────────────────────── */

void Stm32EmuWindow::buildLayout()
{
    lv_obj_set_style_bg_color(screen_, lv_color_hex(COLOR_BACKDROP), 0);
    lv_obj_set_style_bg_opa(screen_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(screen_, 0, 0);
    lv_obj_remove_flag(screen_, LV_OBJ_FLAG_SCROLLABLE);

    front_.create(screen_, &pc_get_led_color);
    lcdContainer_ = buildLcdContainer(screen_);

    // Keyboard capture toggle button, beside the device
    if (!twin_view::active()) buildKeyboardButton(screen_);
#ifndef __EMSCRIPTEN__
    if (!twin_view::active()) buildLiveButton(screen_);
#endif

    // Audio/MIDI/USB connectors where the sockets are on the side walls
    jackPanel_.create(screen_);

    // The card slot on the bottom wall
    sdCardSlot_.create(screen_);
#ifndef __EMSCRIPTEN__
    if (twin_view::active()) {
        jackPanel_.showUsbOnly();
        live_view::createStrip(screen_);
    }
#endif
}

/* ── LCD container (320x240 — hosts the actual GUI) ──────────────────── */

lv_obj_t* Stm32EmuWindow::buildLcdContainer(lv_obj_t* parent)
{
    lv_obj_t* lcd = lv_obj_create(parent);
    lv_obj_set_pos(lcd, LCD_X, LCD_Y);
    lv_obj_set_size(lcd, LCD_W, LCD_H);
    lv_obj_set_style_bg_color(lcd, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lcd, LV_OPA_COVER, 0);
    /* No border or padding: either takes from the content, which is the
     * board's 320x240 at (0,0). Square, as the panel is; the glass round it is
     * in the front's picture. */
    lv_obj_set_style_border_width(lcd, 0, 0);
    lv_obj_set_style_radius(lcd, 0, 0);
    lv_obj_set_style_pad_all(lcd, 0, 0);
    lv_obj_remove_flag(lcd, LV_OBJ_FLAG_SCROLLABLE);

    // Ustaw flex layout i styl, aby status bar był widoczny
    lv_obj_set_flex_flow(lcd, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(lcd, 0, 0);
    lv_obj_set_style_pad_column(lcd, 0, 0);
    lv_obj_set_scrollbar_mode(lcd, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(lcd, LV_OPA_COVER, 0);

    return lcd;
}

/* ── Periodic update timer ───────────────────────────────────────────── */

void Stm32EmuWindow::onUpdateTimer(lv_timer_t* t)
{
    auto* self = (Stm32EmuWindow*)lv_timer_get_user_data(t);

    self->front_.update();
    self->jackPanel_.update();

    // Poll Windows global hotkeys (no-op when not in Global mode)
    self->kbCapture_.processGlobalHotkeys();
}

/* ── A connected CrossPad ─────────────────────────────────────────────── */

#ifndef __EMSCRIPTEN__
/// Beside the top pad row, only while a CrossPad is on the simulator's MIDI input: this window shows it.
void Stm32EmuWindow::buildLiveButton(lv_obj_t* parent)
{
    constexpr int32_t kW = 56, kH = 26;
    liveButton_ = lv_obj_create(parent);
    lv_obj_remove_style_all(liveButton_);
    lv_obj_set_size(liveButton_, kW, kH);
    lv_obj_set_pos(liveButton_, (emu_front::BODY_X + emu_front::BODY_W + WIN_W) / 2 + 3 - kW / 2, emu_front::PAD_CY[0] - kH / 2);
    lv_obj_set_style_radius(liveButton_, kH / 2, 0);
    lv_obj_set_style_bg_color(liveButton_, lv_color_hex(0x18C964), 0);
    lv_obj_set_style_bg_opa(liveButton_, LV_OPA_20, 0);
    lv_obj_set_style_bg_opa(liveButton_, LV_OPA_50, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(liveButton_, 1, 0);
    lv_obj_set_style_border_color(liveButton_, lv_color_hex(0x18C964), 0);
    lv_obj_remove_flag(liveButton_, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE));
    lv_obj_add_flag(liveButton_, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN));
    lv_obj_t* name = lv_label_create(liveButton_);
    lv_label_set_text(name, LV_SYMBOL_USB " LIVE");
    lv_obj_set_style_text_font(name, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(name, lv_color_hex(0x18C964), 0);
    lv_obj_center(name);
    lv_obj_add_event_cb(liveButton_, [](lv_event_t*) { twin_view::toView(); }, LV_EVENT_CLICKED, nullptr);
    lv_timer_create([](lv_timer_t* t) {
        auto* button = static_cast<lv_obj_t*>(lv_timer_get_user_data(t));
        const bool there = midi_devices::hearsCrossPad();
        if (there == lv_obj_has_flag(button, LV_OBJ_FLAG_HIDDEN)) lv_obj_set_flag(button, LV_OBJ_FLAG_HIDDEN, !there);
    }, 500, liveButton_);
}
#endif

/* ── Keyboard capture toggle button ───────────────────────────────────── */

// Beside the device, level with the bottom pad rows
static constexpr int32_t KB_BTN_DIA = 34;
static constexpr int32_t KB_BTN_CX  = (emu_front::BODY_X + emu_front::BODY_W + emu_front::WIN_W) / 2 + 3;
static constexpr int32_t KB_BTN_CY  = emu_front::PAD_CY[2];

void Stm32EmuWindow::buildKeyboardButton(lv_obj_t* parent)
{
    kbButton_ = lv_obj_create(parent);
    lv_obj_set_pos(kbButton_, KB_BTN_CX - KB_BTN_DIA / 2, KB_BTN_CY - KB_BTN_DIA / 2);
    lv_obj_set_size(kbButton_, KB_BTN_DIA, KB_BTN_DIA);

    lv_obj_set_style_radius(kbButton_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(kbButton_, lv_color_hex(0x2A2A2A), 0);
    lv_obj_set_style_bg_opa(kbButton_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(kbButton_, 2, 0);
    lv_obj_set_style_border_color(kbButton_, lv_color_hex(0x505050), 0);
    lv_obj_set_style_pad_all(kbButton_, 0, 0);
    lv_obj_set_style_shadow_width(kbButton_, 0, 0);

    lv_obj_add_flag(kbButton_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(kbButton_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(kbButton_, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_group_remove_obj(kbButton_);

    // Pressed visual feedback
    lv_obj_set_style_bg_opa(kbButton_, LV_OPA_70, LV_STATE_PRESSED);

    // Keyboard icon centered
    kbIcon_ = lv_label_create(kbButton_);
    lv_label_set_text(kbIcon_, LV_SYMBOL_KEYBOARD);
    lv_obj_set_style_text_font(kbIcon_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(kbIcon_, lv_color_hex(0x666666), 0);
    lv_obj_center(kbIcon_);

    // Mode label below the button (outside)
    kbModeLabel_ = lv_label_create(parent);
    lv_label_set_text(kbModeLabel_, "OFF");
    lv_obj_set_style_text_font(kbModeLabel_, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(kbModeLabel_, lv_color_hex(0x555555), 0);
    lv_obj_set_style_text_align(kbModeLabel_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(kbModeLabel_, 60);   // "GLOBAL" is the longest
    lv_obj_set_pos(kbModeLabel_, KB_BTN_CX - 30, KB_BTN_CY + KB_BTN_DIA / 2 + 2);

    // Click callback
    lv_obj_add_event_cb(kbButton_, onKbButtonClicked, LV_EVENT_CLICKED, this);

    updateKeyboardButtonVisual();
}

void Stm32EmuWindow::updateKeyboardButtonVisual()
{
    if (!kbButton_) return;
    auto mode = kbCapture_.mode();

    switch (mode) {
        case KeyboardCapture::Mode::Off:
            lv_obj_set_style_text_color(kbIcon_, lv_color_hex(0x666666), 0);
            lv_obj_set_style_border_color(kbButton_, lv_color_hex(0x505050), 0);
            lv_obj_set_style_shadow_width(kbButton_, 0, 0);
            lv_label_set_text(kbModeLabel_, "OFF");
            lv_obj_set_style_text_color(kbModeLabel_, lv_color_hex(0x555555), 0);
            break;
        case KeyboardCapture::Mode::Focus:
            lv_obj_set_style_text_color(kbIcon_, lv_color_hex(0x00CC66), 0);
            lv_obj_set_style_border_color(kbButton_, lv_color_hex(0x00CC66), 0);
            lv_obj_set_style_shadow_width(kbButton_, 12, 0);
            lv_obj_set_style_shadow_color(kbButton_, lv_color_hex(0x00CC66), 0);
            lv_obj_set_style_shadow_opa(kbButton_, LV_OPA_40, 0);
            lv_obj_set_style_shadow_spread(kbButton_, 1, 0);
            lv_label_set_text(kbModeLabel_, "FOCUS");
            lv_obj_set_style_text_color(kbModeLabel_, lv_color_hex(0x00CC66), 0);
            break;
        case KeyboardCapture::Mode::Global:
            lv_obj_set_style_text_color(kbIcon_, lv_color_hex(0xFF6600), 0);
            lv_obj_set_style_border_color(kbButton_, lv_color_hex(0xFF6600), 0);
            lv_obj_set_style_shadow_width(kbButton_, 12, 0);
            lv_obj_set_style_shadow_color(kbButton_, lv_color_hex(0xFF6600), 0);
            lv_obj_set_style_shadow_opa(kbButton_, LV_OPA_40, 0);
            lv_obj_set_style_shadow_spread(kbButton_, 1, 0);
            lv_label_set_text(kbModeLabel_, "GLOBAL");
            lv_obj_set_style_text_color(kbModeLabel_, lv_color_hex(0xFF6600), 0);
            break;
    }
}

void Stm32EmuWindow::onKbButtonClicked(lv_event_t* e)
{
    auto* self = (Stm32EmuWindow*)lv_event_get_user_data(e);
    self->kbCapture_.cycleMode();
    self->updateKeyboardButtonVisual();
}

/* ── Encoder forwarding ──────────────────────────────────────────────── */

void Stm32EmuWindow::handleEncoderCC(uint8_t value, uint8_t ccRange, uint8_t stepsPerRev)
{
    front_.setFromCC(value, ccRange, stepsPerRev);
}

void Stm32EmuWindow::handleEncoderPress(bool pressed)
{
    front_.handleEncoderPress(pressed);
}
