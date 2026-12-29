/**
 * @file Control.cpp
 * @brief See Control.hpp.
 */
#include "twin/Control.hpp"
#include "twin/Lockstep.hpp"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "crosspad/live/BoardModel.hpp"
#include "crosspad/live/InputWire.hpp"
#include "crosspad-gui/components/mode_overlay.h"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/design/cp_scale.h"
#include "hal/hal.h"
#include "pc_stubs/GuiThread.hpp"
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "stm32_emu/front/FrontGeometry.hpp"

namespace twin_control {
namespace {

namespace live = crosspad::live;
namespace g = emu_front;
using crosspad::control::PadInput;
using live::Input;
using live::InputKind;
using live::InputRefusal;
using live::PointerPhase;

constexpr double  kMoveMs = 8;            // from one place of the pointer to the next: the panel's own pace
constexpr double  kRefusedMs = 2500;      // how long a refusal is said
constexpr uint8_t kMouseVelocity = 127;   // as the simulator's pads
constexpr int     kNone = -1;

lv_display_t* s_disp = nullptr;
bool s_device = false;
std::function<void(const uint8_t*, size_t)> s_send;
std::mutex s_outMutex;
std::vector<Input> s_out;                 // the port is the LVGL thread's: what other threads say waits here
std::atomic<bool> s_ready{false};
std::atomic<uint16_t> s_padsHeld{0};
std::atomic<uint8_t> s_refused{0};
std::atomic<bool> s_refusedNew{false};

/* The LVGL thread's: SDL's events come there. */
double s_now = 0, s_sentAt = 0, s_movedAt = 0, s_refusedAt = -1e9, s_powerAt = 0;
struct Point { int x, y; };
bool  s_pointer = false, s_moved = false, s_push = false, s_power = false;
Point s_at{0, 0};
int   s_mousePad = kNone;                 // the drawn pad under the button
lv_obj_t* s_button = nullptr;
void (*s_clicked)() = nullptr;

void flush()
{
    std::vector<Input> out;
    {
        std::lock_guard<std::mutex> l(s_outMutex);
        out.swap(s_out);
    }
    for (const Input& in : out) {
        uint8_t f[live::kInputFrame];
        s_send(f, live::inputFrame(f, in));
    }
}

void put(InputKind kind, int a = 0, int b = 0, int c = 0)
{
    if (!s_ready.load()) return;
    {
        std::lock_guard<std::mutex> l(s_outMutex);
        s_out.push_back({kind, (uint8_t)a, (uint16_t)b, (uint16_t)c});
    }
    if (pc_gui::onGuiThread()) flush();
    else                       pc_gui::post(flush);
}
void pointer(PointerPhase phase) { s_moved = false; put(InputKind::Pointer, (int)phase, s_at.x, s_at.y); }

/// The app in front shows here that it is used on the CrossPad (apps/firmware): what lies under the pointer there is
/// not seen, so it is not touched. The top bar and the power button lead out.
constexpr int kTopBarH = 40;
bool unseen()
{
    const bool more = crosspad_gui::mode_overlay_more_is_open();       // ... with its firmware kits
    if (crosspad_gui::mode_overlay_is_open() && !more) return false;   // the map lies over the app, on both
    const auto one = [](const std::string& app) { return app == "Firmware" || app == "Load App from SD"; };
    uint32_t tick = 0;
    const std::string boardApp = live::boardModel().place(tick).app;
    if (!more && !one(twin::appName()) && !one(boardApp)) return false;
    s_refusedAt = s_now;
    s_refused.store((uint8_t)InputRefusal::OnDevice);
    return true;
}

/// The window's pixel on the display.
Point onDisplay(int x, int y)
{
    const float zoom = lv_sdl_window_get_zoom(s_disp);
    return {(int)(x / zoom), (int)(y / zoom)};
}
/// ... and on the CrossPad's panel, which it may lie beside.
Point onPanel(const Point& p)
{
    return s_device ? Point{p.x - g::LCD_X, p.y - g::LCD_Y} : Point{(int)(p.x / cp_ui_scale()), (int)(p.y / cp_ui_scale())};
}
Point within(const Point& p) { return {std::clamp(p.x, 0, g::LCD_W - 1), std::clamp(p.y, 0, g::LCD_H - 1)}; }

int padAt(const Point& p)
{
    constexpr int kHalf = g::PAD_SIZE / 2 + 3;
    for (int i = 0; i < 16; ++i)
        if (std::abs(p.x - g::PAD_CX[i % 4]) <= kHalf && std::abs(p.y - g::PAD_CY[3 - i / 4]) <= kHalf) return i;
    return kNone;
}
bool onKnob(const Point& p)
{
    const int dx = p.x - g::KNOB_CX, dy = p.y - g::KNOB_CY;
    return dx * dx + dy * dy <= g::KNOB_D * g::KNOB_D / 4;
}
bool onPower(const Point& p)
{
    const int edge = g::BODY_X + g::BODY_W;
    return p.x >= edge - 10 && p.x < edge + 34 && std::abs(p.y - g::POWER_Y) <= 26;
}
bool onButton(const Point& p)
{
    if (!s_button) return false;
    lv_area_t a;
    lv_obj_get_coords(s_button, &a);
    return p.x >= a.x1 && p.x <= a.x2 && p.y >= a.y1 && p.y <= a.y2;
}

void push(bool down)
{
    if (down == s_push || (down && unseen())) return;
    s_push = down;
    put(InputKind::Push, down);
}

void press(const Point& p)
{
    if (onButton(p)) { s_clicked(); return; }
    const Point lcd = onPanel(p), in = within(lcd);
    if (lcd.x == in.x && lcd.y == in.y) {
        if (lcd.y >= kTopBarH && unseen()) return;
        s_at = in;
        s_pointer = true;
        pointer(PointerPhase::Down);
    } else if (!s_device) {
        return;
    } else if (const int hit = padAt(p); hit != kNone) {
        s_mousePad = hit;
        pad(PadInput::Press, (uint8_t)hit, kMouseVelocity);
    } else if (onKnob(p)) {
        push(true);
    } else if (onPower(p)) {
        powerButton(true);
    }
}

void lift()
{
    if (s_pointer) pointer(PointerPhase::Up);
    s_pointer = false;
    if (s_mousePad != kNone) pad(PadInput::Release, (uint8_t)s_mousePad, 0);
    s_mousePad = kNone;
    push(false);
    powerButton(false);
}

/// Pushed and polled on the LVGL thread, like the touch driver's events (hal.c).
int watch(void*, SDL_Event* e)
{
    const Uint32 window = SDL_GetWindowID(sdl_hal_window(s_disp));
    switch (e->type) {
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            if (e->button.windowID != window) return 0;
            const bool down = e->type == SDL_MOUSEBUTTONDOWN;
            if (e->button.button == SDL_BUTTON_MIDDLE) push(down);
            else if (e->button.button == SDL_BUTTON_RIGHT) powerButton(down);
            else if (e->button.button != SDL_BUTTON_LEFT) return 0;
            else if (down) press(onDisplay(e->button.x, e->button.y));
            else lift();
            break;
        }
        case SDL_MOUSEMOTION:
            if (e->motion.windowID != window || !s_pointer) return 0;
            s_at = within(onPanel(onDisplay(e->motion.x, e->motion.y)));
            s_moved = true;                 // sent by poll(): a mouse says it a thousand times a second
            break;
        case SDL_MOUSEWHEEL: {
            int turn = -e->wheel.y;
#if SDL_VERSION_ATLEAST(2, 0, 18)
            if (!turn) turn = -(int)lroundf(e->wheel.preciseY);
#endif
            if (turn && !unseen()) put(InputKind::Turn, 64 + std::clamp(turn, -63, 63));
            break;
        }
        case SDL_WINDOWEVENT:
            if (e->window.windowID == window &&
                (e->window.event == SDL_WINDOWEVENT_LEAVE || e->window.event == SDL_WINDOWEVENT_FOCUS_LOST)) lift();
            break;
        default:
            break;
    }
    return 0;
}

} // namespace

void start(lv_display_t* disp, bool device, std::function<void(const uint8_t*, size_t)> send)
{
    s_disp = disp;
    s_device = device;
    s_send = std::move(send);
    SDL_AddEventWatch(watch, nullptr);
}

void poll(double now, bool isReady)
{
    s_now = now;
    if (s_refusedNew.exchange(false)) s_refusedAt = now;
    if (isReady != s_ready.load()) {
        // What was held is over on both sides: the CrossPad lets go by itself.
        s_ready.store(isReady);
        s_pointer = s_push = s_power = false;
        s_mousePad = kNone;
        s_padsHeld.store(0);
    }
    if (!isReady) return;
    if (s_moved && now - s_movedAt >= kMoveMs) {
        s_movedAt = now;
        s_sentAt = now;
        pointer(PointerPhase::Move);
    }
    if (s_power && now - s_powerAt >= crosspad_gui::kPowerHoldMs) {
        s_power = false;
        power(true);
    }
    if ((s_pointer || s_push || s_padsHeld.load()) && now - s_sentAt >= live::kInputAliveMs) {
        s_sentAt = now;
        put(InputKind::Alive);
    }
}

bool ready() { return s_ready.load(); }

void onFrame(const uint8_t* d, size_t n)
{
    live::Input in;
    if (!live::parseInput(d, n, in) || in.kind != InputKind::Refused) return;
    s_refused.store(in.a);
    s_refusedNew.store(true);
}

const char* refusal()
{
    if (s_now - s_refusedAt > kRefusedMs) return "";
    switch ((InputRefusal)s_refused.load()) {
        case InputRefusal::OnDevice:    return "The CrossPad waits for a hand on it: a computer may not answer, type or install this.";
        case InputRefusal::SwitchedOff: return "The CrossPad does not take this: its Settings have \"Control from computer\" off.";
        case InputRefusal::None:        break;
    }
    return "";
}

void pad(PadInput kind, uint8_t n, uint8_t value)
{
    if (n > 15) return;
    const uint16_t bit = (uint16_t)(1u << n);
    switch (kind) {
        case PadInput::Press:    s_padsHeld.fetch_or(bit); put(InputKind::Pad, n, std::max<int>(value, 1)); break;
        case PadInput::Release:  s_padsHeld.fetch_and((uint16_t)~bit); put(InputKind::Pad, n, 0); break;
        case PadInput::Pressure: put(InputKind::Pressure, n, value); break;
        case PadInput::Pan:      break;       // not on this wire
    }
}

void powerButton(bool down)
{
    if (down && !s_power) {
        s_power = true;
        s_powerAt = s_now;
    } else if (!down && s_power) {
        s_power = false;
        power(false);
    }
}
void power(bool hold) { put(InputKind::Power, hold); }

void setButton(lv_obj_t* button, void (*clicked)())
{
    s_button = button;
    s_clicked = clicked;
}

} // namespace twin_control
