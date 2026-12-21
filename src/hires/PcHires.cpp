#include "PcHires.hpp"

#include "PcHiresFonts.hpp"
#include "crosspad_app.hpp"
#include "crosspad-gui/design/cp_scale.h"

#include <algorithm>
#include <cstdio>

namespace {

float s_scale = 1.0f;
lv_timer_t* s_rebuild = nullptr;

float scale_for(lv_display_t* disp)
{
    const float w = (float)lv_display_get_horizontal_resolution(disp) / 320.0f;
    const float h = (float)lv_display_get_vertical_resolution(disp) / 240.0f;
    // Quarter steps: a window dragged a pixel wider changes nothing.
    const float k = std::max(1.0f, std::min(w, h));
    return (float)(int)(k * 4.0f) / 4.0f;
}

void apply(lv_display_t* disp)
{
    const float k = scale_for(disp);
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
    /* A new size, even at the same scale, is a new layout. A window being
     * dragged sends a resize per step: the screens are built again once it
     * has rested a quarter of a second. */
    if (!s_rebuild) {
        s_rebuild = lv_timer_create([](lv_timer_t*) { crosspad_app_rebuild_ui(); }, 250, nullptr);
        lv_timer_set_repeat_count(s_rebuild, 1);
        lv_timer_set_auto_delete(s_rebuild, false);
    } else {
        lv_timer_set_repeat_count(s_rebuild, 1);
        lv_timer_reset(s_rebuild);
        lv_timer_resume(s_rebuild);
    }
    printf("[Hires] %dx%d, UI scale %.2f\n", (int)lv_display_get_horizontal_resolution(disp),
           (int)lv_display_get_vertical_resolution(disp), (double)k);
}

}  // namespace

void pc_hires_attach(lv_display_t* disp)
{
    lv_display_add_event_cb(
        disp, [](lv_event_t* e) { apply((lv_display_t*)lv_event_get_target(e)); },
        LV_EVENT_RESOLUTION_CHANGED, nullptr);
    apply(disp);
}

float pc_hires_scale() { return s_scale; }
