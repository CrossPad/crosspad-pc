#pragma once

/**
 * The Montserrat fonts at the UI scale (crosspad-gui's cp_scale.h).
 *
 * The UI names LVGL's fonts, &lv_font_montserrat_14 and the rest. In this
 * build those symbols are defined here, not by the bitmap fonts: at scale 1
 * each holds a copy of the bitmap font of its size (crosspad-gui's, with the
 * accented letters, or LVGL's), exactly what the board draws; at any other
 * scale it holds Montserrat drawn from its TTF at that many times the size,
 * the LVGL symbols from FontAwesome behind it. No screen changes its fonts.
 */

/// Fill every lv_font_montserrat_* for this scale. On the LVGL thread; the
/// caller redraws (or rebuilds) what is on the screen afterwards.
void pc_hires_fonts_apply(float scale);
