#include "PcHires.hpp"

#include "PcHiresFonts.hpp"
#include "crosspad_app.hpp"
#include "crosspad-gui/components/app_orchestrator.h"
#include "crosspad-gui/design/cp_scale.h"
#include "crosspad/control/AppName.hpp"
#include "hal/hal.h"
#include "twin/Follow.hpp"
#include "lvgl/src/drivers/sdl/lv_sdl_private.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

namespace {

float s_scale   = 1.0f;
bool  s_applied = false;

// The resizable window (follow()).
lv_display_t* s_disp   = nullptr;
SDL_threadID  s_thread = 0;
bool          s_frame  = false;   // the display's buffer holds a whole frame
uint32_t      s_nextAt = 0;
uint32_t      s_cost   = 0;       // what the last build of the screens took
int           s_seenW = 0, s_seenH = 0;
uint32_t      s_seenAt = 0;       // when the window last changed its size
bool          s_board  = false;   // laid out as the board's 320x240 (crosspad_app_hires_board())

/* A build this quick is done at every new size of a dragged window. A slower
 * one waits for the hand to rest: no event is served while it runs, so in a
 * moving window the picture would fall behind the edge. The last frame,
 * stretched, follows meanwhile. */
constexpr uint32_t kQuickMs = 50;
constexpr uint32_t kRestMs  = 100;

float scale_for(int32_t hor, int32_t ver)
{
    const float w = (float)hor / 320.0f;
    const float h = (float)ver / 240.0f;
    // Quarter steps: a window dragged a pixel wider changes nothing.
    const float k = std::max(1.0f, std::min(w, h));
    return (float)(int)(k * 4.0f) / 4.0f;
}

/* Drawn for the panel's 320x240 dot by dot, so not at any other scale: while
 * one of these is in front the display is that size and the window magnifies
 * it. */
bool fixed_size_app()
{
    static constexpr const char* kApps[] = {"Acid", "BeatFlow", "Doom", "Drift", "Grain", "Sdr"};
    auto* app = crosspad_gui::AppOrchestrator::getInstance().getRunningApp();
    if (!app || !app->isStarted()) return false;
    const char* name = app->getName();
    return std::any_of(std::begin(kApps), std::end(kApps),
                       [name](const char* a) { return crosspad::control::appNameMatches(name, a); });
}

/* What the scale sets; a new size at the same scale needs none of it. */
void apply(lv_display_t* disp)
{
    const float k = scale_for(lv_display_get_horizontal_resolution(disp),
                              lv_display_get_vertical_resolution(disp));
    if (k == s_scale && s_applied) return;
    s_applied = true;
    if (k != s_scale) {
        s_scale = k;
        cp_set_ui_scale(k);
        pc_hires_fonts_apply(k);
        lv_display_set_dpi(disp, (int32_t)((float)LV_DPI_DEF * k + 0.5f));
    }
#if LV_USE_THEME_DEFAULT
    // The default theme's paddings, scrollbars and knobs come from the DPI.
    lv_theme_default_init(disp, lv_theme_get_color_primary(nullptr),
                          lv_theme_get_color_secondary(nullptr),
                          LV_THEME_DEFAULT_DARK, LV_FONT_DEFAULT);
#endif
    lv_obj_report_style_change(nullptr);
    printf("[Hires] %dx%d, UI scale %.2f\n", (int)lv_display_get_horizontal_resolution(disp),
           (int)lv_display_get_vertical_resolution(disp), (double)k);
}

/* While the person drags an edge: every new size shows the last frame
 * stretched over the window at once (LVGL's redraw), also where the loop does
 * not run -- Windows and macOS pump a resize from inside the system's own
 * loop, and only an event watch hears of it. */
int window_watch(void*, SDL_Event* e)
{
    if (e->type != SDL_WINDOWEVENT ||
        (e->window.event != SDL_WINDOWEVENT_SIZE_CHANGED &&
         e->window.event != SDL_WINDOWEVENT_EXPOSED))
        return 0;
    if (SDL_ThreadID() != s_thread || !s_frame ||
        e->window.windowID != SDL_GetWindowID(sdl_hal_window(s_disp)))
        return 0;
    lv_sdl_backend_ops.redraw(s_disp);
    return 0;
}

/* The display takes the window's size, while it is being dragged too, and the
 * screens are built again for it: they size their widgets in pixels, so a new
 * area is a new layout even at the same scale. Taken down first, so that a new
 * scale is not applied over widgets about to go. After each build it rests as
 * long as that took, so that the events and the stretched frames keep half of
 * the loop. LVGL's driver is kept off the size events (sdl_hal_hires()), and
 * off setting the window's size back. */
void follow(lv_timer_t*)
{
    SDL_Window* win = sdl_hal_window(s_disp);
    if (!win || (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED)) return;
    // The window is sized in points, the display in the renderer's pixels:
    // two to a point on a Retina screen, the same number elsewhere.
    SDL_Renderer* ren = (SDL_Renderer*)lv_sdl_window_get_renderer(s_disp);
    int w = 0, h = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(win, &pw, &ph);
    if (SDL_GetRendererOutputSize(ren, &w, &h) != 0) { w = pw; h = ph; }
    const bool scaled = w != pw || h != ph;
    // Fullscreen is one more size of the window; "force 4:3" takes its middle.
    const bool full = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
    if (full && crosspad_app_fullscreen_4x3() && w * 3 > h * 4) w = h * 4 / 3;
    // A view of a CrossPad is its panel, whatever the window.
    const bool panel = twin_view::active();
    if (panel) { w = std::min(w, h * 4 / 3); h = std::min(h, w * 3 / 4); }
    const bool fixed = fixed_size_app();
    /* The board's layout: exactly 320x240 at the scale the window allows, so
     * every screen keeps the proportions it has on the CrossPad. A quarter
     * step of 320x240 is whole pixels; the renderer draws it one to one in
     * the middle (integer scale 1), the bars round it black. */
    const bool board = !panel && !fixed && crosspad_app_hires_board();
    if (board) {
        const float k = scale_for(w, h);
        w = (int)(320.0f * k);
        h = (int)(240.0f * k);
    }
    if (board != s_board) {
        s_board = board;
        SDL_RenderSetIntegerScale(ren, board ? SDL_TRUE : SDL_FALSE);
    }
    if (fixed && w > 0 && h > 0) {
        // Whole or large steps stay sharp; in between a dot would be one wide here and two there.
        const float zoom = std::min((float)w / 320.0f, (float)h / 240.0f);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, zoom < 3.0f && zoom != (float)(int)zoom ? "linear" : "nearest");
        w = 320;
        h = 240;
    }
    /* The same board's size in a window of another shape builds nothing below,
     * and its place in the window is set all the same. */
    if (board && w == lv_display_get_horizontal_resolution(s_disp) && h == lv_display_get_vertical_resolution(s_disp)) {
        int lw = 0, lh = 0;
        SDL_RenderGetLogicalSize(ren, &lw, &lh);
        if (lw != w || lh != h) {
            SDL_RenderSetLogicalSize(ren, w, h);
            lv_sdl_backend_ops.redraw(s_disp);
        }
    }
    if (w <= 0 || h <= 0 || (w == lv_display_get_horizontal_resolution(s_disp) &&
                             h == lv_display_get_vertical_resolution(s_disp)))
        return;
    const uint32_t now = SDL_GetTicks();
    if (w != s_seenW || h != s_seenH) {
        s_seenW  = w;
        s_seenH  = h;
        s_seenAt = now;
    }
    if (s_cost > kQuickMs && now - s_seenAt < kRestMs) return;
    if ((int32_t)(now - s_nextAt) < 0) return;

    crosspad_app_teardown_ui();
    auto* dsc = (lv_sdl_window_t*)lv_display_get_driver_data(s_disp);
    s_frame = false;   // the buffers are new until the refresh below
    dsc->ignore_size_chg = 1;
    lv_display_set_resolution(s_disp, w, h);
    /* One display pixel to one of the screen's. The renderer's logical size
     * centres a 4:3 display fullscreen or in a wider window, and brings the
     * mouse, which comes in points, into the display's pixels. */
    const bool mapped = full || panel || scaled || fixed || board;
    SDL_RenderSetLogicalSize(ren, mapped ? w : 0, mapped ? h : 0);
    dsc->ignore_size_chg = 0;
    crosspad_app_rebuild_ui();
    lv_refr_now(s_disp);
    s_cost   = SDL_GetTicks() - now;
    s_nextAt = SDL_GetTicks() + s_cost;
    printf("[Hires] %dx%d built in %u ms\n", w, h, (unsigned)s_cost);
}

}  // namespace

void pc_hires_attach(lv_display_t* disp)
{
    lv_display_add_event_cb(
        disp, [](lv_event_t* e) { apply((lv_display_t*)lv_event_get_target(e)); },
        LV_EVENT_RESOLUTION_CHANGED, nullptr);
    apply(disp);
    s_disp   = disp;
    s_thread = SDL_ThreadID();
    lv_display_add_event_cb(disp, [](lv_event_t*) { s_frame = true; },
                            LV_EVENT_RENDER_READY, nullptr);
    SDL_AddEventWatch(window_watch, nullptr);
    lv_timer_create(follow, 5, nullptr);
}

float pc_hires_scale() { return s_scale; }
