#pragma once

#include "lvgl/lvgl.h"

/**
 * Hi-res (--hires): the UI scale follows the display.
 *
 * The scale is how many times the board's 320x240 panel fits the display,
 * fractions included (4.5 on 1920x1080). It sets crosspad-gui's cp_scale.h,
 * draws the Montserrat fonts at that size (PcHiresFonts.hpp), and scales
 * LVGL's own widgets through the display's DPI. Made again whenever the
 * display changes resolution. With resizable_window the display follows the
 * window's size while it is dragged.
 */
void pc_hires_attach(lv_display_t* disp, bool resizable_window);

/// The scale the UI is drawn at: 1 without --hires.
float pc_hires_scale();
