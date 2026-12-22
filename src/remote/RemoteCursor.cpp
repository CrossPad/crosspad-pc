#include "RemoteCursor.hpp"

#include "hal/hal.h"
#include <SDL.h>

// A build from a firmware checkout takes its crosspad-gui, which may have no
// UI scale.
#if __has_include("crosspad-gui/design/cp_scale.h")
#include "crosspad-gui/design/cp_scale.h"
#else
static float cp_ui_scale() { return 1.0f; }
#endif

#include <algorithm>

namespace remote {
namespace {

/* Design pixels (the board's), taken times the UI scale: the drawing is made
 * of vectors, sharp at any of them. */
constexpr float kReach    = 30.0f;   // the object's half size, around the tip
constexpr float kRingFrom = 5.0f;
constexpr float kRingTo   = 27.0f;
constexpr float kDot      = 9.0f;
constexpr uint32_t kRingMs = 450;
constexpr uint32_t kIdleMs = 1500;
constexpr uint32_t kAccent = 0xFF2D5A;

lv_display_t* s_disp  = nullptr;
lv_obj_t*     s_obj   = nullptr;
lv_timer_t*   s_timer = nullptr;
bool          s_down  = false;
uint32_t      s_pressedAt = 0;
uint32_t      s_actedAt   = 0;
int           s_x = 0, s_y = 0;

void draw_cb(lv_event_t* e)
{
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords((lv_obj_t*)lv_event_get_target(e), &a);
    const float k  = cp_ui_scale();
    const float cx = (float)a.x1 + kReach * k;
    const float cy = (float)a.y1 + kReach * k;

    auto circle = [&](float r, lv_opa_t fill, lv_opa_t edge, float width) {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.radius       = LV_RADIUS_CIRCLE;
        d.bg_color     = lv_color_hex(kAccent);
        d.bg_opa       = fill;
        d.border_color = lv_color_hex(kAccent);
        d.border_opa   = edge;
        d.border_width = (int32_t)(width * k + 0.5f);
        const lv_area_t c = {(int32_t)(cx - r * k), (int32_t)(cy - r * k),
                             (int32_t)(cx + r * k), (int32_t)(cy + r * k)};
        lv_draw_rect(layer, &d, &c);
    };

    const uint32_t age = lv_tick_elaps(s_pressedAt);
    if (age < kRingMs) {
        const float t = (float)age / (float)kRingMs;
        const float ease = 1.0f - (1.0f - t) * (1.0f - t);
        circle(kRingFrom + (kRingTo - kRingFrom) * ease, LV_OPA_TRANSP,
               (lv_opa_t)(255.0f * (1.0f - t)), 2.5f);
    }
    if (s_down) circle(kDot, LV_OPA_50, LV_OPA_COVER, 1.5f);

    // The arrow, its tip on the point.
    static const float kShape[][2] = {{0, 0},     {0, 17},    {4, 13.2f}, {7, 19.5f},
                                      {10, 18},   {7, 12},    {12.2f, 12}};
    lv_point_precise_t p[7];
    for (int i = 0; i < 7; i++) {
        p[i].x = (lv_value_precise_t)(cx + kShape[i][0] * k);
        p[i].y = (lv_value_precise_t)(cy + kShape[i][1] * k);
    }
    static const int kFill[][3] = {{0, 1, 2}, {0, 2, 6}, {2, 3, 4}, {2, 4, 5}, {2, 5, 6}};
    for (const auto& f : kFill) {
        lv_draw_triangle_dsc_t d;
        lv_draw_triangle_dsc_init(&d);
        d.color = lv_color_white();
        d.opa   = LV_OPA_COVER;
        for (int i = 0; i < 3; i++) d.p[i] = p[f[i]];
        lv_draw_triangle(layer, &d);
    }
    // Where two triangles meet their soft edges leave a seam: white over it.
    static const int kSeams[][2] = {{0, 2}, {2, 6}, {2, 4}, {2, 5}};
    for (const auto& m : kSeams) {
        lv_draw_line_dsc_t d;
        lv_draw_line_dsc_init(&d);
        d.color = lv_color_white();
        d.width = std::max(1, (int)(0.8f * k + 0.5f));
        d.p1    = p[m[0]];
        d.p2    = p[m[1]];
        lv_draw_line(layer, &d);
    }
    for (int i = 0; i < 7; i++) {
        lv_draw_line_dsc_t d;
        lv_draw_line_dsc_init(&d);
        d.color       = lv_color_black();
        d.width       = std::max(1, (int)(1.2f * k + 0.5f));
        d.round_start = 1;
        d.round_end   = 1;
        d.p1 = p[i];
        d.p2 = p[(i + 1) % 7];
        lv_draw_line(layer, &d);
    }
}

void hide()
{
    if (!s_obj) return;
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
    lv_timer_pause(s_timer);
    s_down = false;
}

void tick(lv_timer_t*)
{
    if (!s_down && lv_tick_elaps(s_actedAt) > kIdleMs) {
        hide();
    } else if (lv_tick_elaps(s_pressedAt) < kRingMs + 40) {
        lv_obj_invalidate(s_obj);
    }
}

void show(int x, int y)
{
    if (!s_obj) return;
    s_x = x;
    s_y = y;
    s_actedAt = lv_tick_get();
    const float k = cp_ui_scale();
    const int32_t size  = (int32_t)(2.0f * kReach * k);
    const int32_t reach = (int32_t)(kReach * k);
    lv_obj_set_size(s_obj, size, size);
    lv_obj_set_pos(s_obj, x - reach, y - reach);
    lv_obj_remove_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(s_obj);
    lv_timer_resume(s_timer);
}

/* The person's own mouse moving: the drawn pointer is out of their way. The
 * events come from SDL's pump, on the LVGL thread. */
int human_watch(void*, SDL_Event* e)
{
    if (e->type == SDL_MOUSEMOTION && e->motion.which != CROSSPAD_REMOTE_MOUSE_ID &&
        (e->motion.xrel || e->motion.yrel) && s_obj &&
        !lv_obj_has_flag(s_obj, LV_OBJ_FLAG_HIDDEN))
        hide();
    return 0;
}

}  // namespace

void cursor_init(lv_display_t* disp)
{
    if (s_obj) return;
    s_disp = disp;
    lv_obj_t* top = lv_display_get_layer_sys(disp);
    // Part of it may hang over an edge: the layer must not scroll for that.
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    s_obj = lv_obj_create(top);
    lv_obj_remove_style_all(s_obj);
    lv_obj_remove_flag(s_obj, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_obj, draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
    s_timer = lv_timer_create(tick, 16, nullptr);
    lv_timer_pause(s_timer);
    SDL_AddEventWatch(human_watch, nullptr);
}

void cursor_press(int x, int y)
{
    s_down = true;
    s_pressedAt = lv_tick_get();
    show(x, y);
}

void cursor_move(int x, int y) { show(x, y); }

void cursor_release()
{
    s_down = false;
    show(s_x, s_y);
}

bool cursor_hide()
{
    if (!s_obj || lv_obj_has_flag(s_obj, LV_OBJ_FLAG_HIDDEN)) return false;
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
    return true;
}

void cursor_unhide()
{
    if (s_obj) lv_obj_remove_flag(s_obj, LV_OBJ_FLAG_HIDDEN);
}

}  // namespace remote
