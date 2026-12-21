#pragma once

#include "lvgl/lvgl.h"

/**
 * The pointer of the control port: drawn by LVGL where its click or drag is,
 * with a ring at each press, so that a person watching sees what is being
 * done. The person's own pointer is the system's and is not touched. It leaves
 * 1.5 s after the last remote action, and at once when the person moves their
 * mouse. All on the LVGL thread; coordinates are the display's.
 */
namespace remote {

void cursor_init(lv_display_t* disp);

void cursor_press(int x, int y);
void cursor_move(int x, int y);
void cursor_release();

/// Out of the framebuffer for a screenshot: true if it was there, and then
/// cursor_unhide() brings it back.
bool cursor_hide();
void cursor_unhide();

}  // namespace remote
