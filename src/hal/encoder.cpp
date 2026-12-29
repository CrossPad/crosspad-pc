/**
 * @file encoder.cpp
 * @brief The rotary encoder: the mouse wheel turns it, the middle button
 *        pushes it, the control port does both.
 *
 * Read on LVGL's timer, as the board's is (indev/encoder.h of platform-idf),
 * so a button held down becomes a long press; LVGL's own mousewheel driver is
 * read only when an event comes. A turn or a push that began and ended
 * between two reads is not lost: each read takes one step of the queue.
 */

#include "hal.h"

#include <SDL.h>
#include <cmath>
#include <deque>

#include "crosspad-gui/components/encoder_accel.h"

namespace {

struct Step {
    int  detents;   ///< a person's, sped up by the setting
    int  exact;     ///< the control port's, never
    bool down;
};

std::deque<Step> s_steps;
bool             s_down = false;

void encoder_read(lv_indev_t* indev, lv_indev_data_t* data)
{
    Step s = {0, 0, s_down};
    if (!s_steps.empty()) {
        s = s_steps.front();
        s_steps.pop_front();
    }
    data->enc_diff = (int16_t)(crosspad_gui::encoder_accel_steps(indev, lv_tick_get(), s.detents) + s.exact);
    data->state = s.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = !s_steps.empty();
}

/// Pushed and polled on the LVGL thread, like the touch driver's events (hal.c).
int encoder_watch(void*, SDL_Event* e)
{
    if (e->type == SDL_MOUSEWHEEL) {
#ifdef __EMSCRIPTEN__
        const int d = e->wheel.y > 0 ? -1 : e->wheel.y < 0 ? 1 : 0;   // Emscripten scales it wrong
#else
        int d = -e->wheel.y;
#if SDL_VERSION_ATLEAST(2, 0, 18)
        if (d == 0) d = -(int)lroundf(e->wheel.preciseY);   // all sdl2-compat keeps of a pushed event
#endif
#endif
        if (s_steps.empty() || s_steps.back().down != s_down) s_steps.push_back({0, 0, s_down});
        (e->wheel.which == CROSSPAD_REMOTE_MOUSE_ID ? s_steps.back().exact : s_steps.back().detents) += d;
    } else if ((e->type == SDL_MOUSEBUTTONDOWN || e->type == SDL_MOUSEBUTTONUP) &&
               e->button.button == SDL_BUTTON_MIDDLE) {
        s_down = e->type == SDL_MOUSEBUTTONDOWN;
        s_steps.push_back({0, 0, s_down});
    }
    return 0;
}

} // namespace

int sdl_encoder_key_filter(SDL_Event* e)
{
    static bool pushed = false;                    // by Enter
    if (e->type != SDL_KEYDOWN && e->type != SDL_KEYUP) return 1;
    const SDL_Keycode k = e->key.keysym.sym;
    const bool down = e->type == SDL_KEYDOWN;
    // Enter let go with a modifier down by then still lets the encoder go.
    const bool release = pushed && !down && (k == SDLK_RETURN || k == SDLK_KP_ENTER);
    if (!release && (e->key.keysym.mod & (KMOD_GUI | KMOD_CTRL | KMOD_ALT))) return 1;   // the system's shortcuts
    int turn = 0;
    if (k == SDLK_UP || k == SDLK_LEFT) turn = -1;
    else if (k == SDLK_DOWN || k == SDLK_RIGHT) turn = 1;
    else if (k != SDLK_RETURN && k != SDLK_KP_ENTER) return 1;
    SDL_Event out = {};
    out.common.timestamp = e->common.timestamp;
    if (turn) {
        if (!down) return 0;                       // held, it repeats: one step a repeat
        out.type = SDL_MOUSEWHEEL;
        out.wheel.windowID = e->key.windowID;
        out.wheel.y = -turn;                       // the wheel's sense: down is the next one
        out.wheel.which = CROSSPAD_REMOTE_MOUSE_ID;   // exact: a key is not sped up
    } else {
        if (e->key.repeat || (!down && !release)) return 0;
        pushed = down;
        out.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        out.button.windowID = e->key.windowID;
        out.button.which = CROSSPAD_REMOTE_MOUSE_ID;
        out.button.button = SDL_BUTTON_MIDDLE;
        out.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    }
    *e = out;
    return 1;
}

int sdl_encoder_pending(void) { return (int)s_steps.size(); }

lv_indev_t* sdl_encoder_create(lv_display_t* disp)
{
    lv_indev_t* indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_ENCODER);
    lv_indev_set_read_cb(indev, encoder_read);
    lv_indev_set_display(indev, disp);
    SDL_AddEventWatch(encoder_watch, nullptr);
    return indev;
}
