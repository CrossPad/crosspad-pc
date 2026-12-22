/**
 * @file hal.h
 *
 */

#ifndef LV_VSCODE_HAL_H
#define LV_VSCODE_HAL_H

#include "lvgl/lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif

/*********************
 *      INCLUDES
 *********************/

/*********************
 *      DEFINES
 *********************/

/* The `which` of the mouse events the control port pushes, so that they are
 * told from the person's own (remote/RemoteCursor.hpp). */
#define CROSSPAD_REMOTE_MOUSE_ID 0x43505243u

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 * GLOBAL PROTOTYPES
 **********************/

/**
 * Initialize the Hardware Abstraction Layer (HAL) for the LVGL graphics
 * library
 */
lv_display_t * sdl_hal_init(int32_t w, int32_t h);

/** Calls quit() when the window is closed. After sdl_hal_init(). */
void sdl_hal_on_quit(void (*quit)(void));

/**
 * The rotary encoder input device: wheel to rotate, middle click to push
 * (encoder.cpp). NULL before sdl_hal_init().
 */
lv_indev_t * sdl_hal_get_encoder(void);
lv_indev_t * sdl_encoder_create(lv_display_t * disp);
/* Turns and presses LVGL has not read yet: 0 once the UI has had them all. */
int sdl_encoder_pending(void);
/* The arrow keys turn the encoder (up and left back, down and right on) and
 * Enter pushes it: the key event is made into the wheel or middle-button
 * event the control port sends (remote/VerbsUi.cpp), so the drawn knob turns
 * too and LVGL's keyboard never gets them -- its group is the default one,
 * every widget made lands in it, and an arrow there moved a focus nobody
 * sees. An SDL event filter's verdict: 0 drops the event. */
union SDL_Event;
int sdl_encoder_key_filter(union SDL_Event * e);
/* Files and folders dropped on the window: their samples copied onto the
 * card (DropFiles.cpp; not in the browser build). The same verdict. */
int sdl_drop_filter(union SDL_Event * e);

/* The mouse, as the board's touch panel (see hal.c). */
lv_indev_t * sdl_hal_get_mouse(void);

/* The mouse is no touch panel and no encoder any more: a view of another CrossPad takes no
 * input (twin/Follow.hpp). */
void sdl_hal_ignore_pointer(void);

/* The SDL window a display draws into. A board's LVGL 9.3 has no
 * lv_sdl_window_get_window(); there it is the window of the display's renderer. */
struct SDL_Window;
struct SDL_Window * sdl_hal_window(lv_display_t * disp);

/**
 * A window that shows a picture of one size (the device, --lcd): at the
 * monitor's scaling, and no larger than the screen. After sdl_hal_init().
 */
void sdl_hal_fit_window(lv_display_t * disp);

/**
 * The window over the whole monitor (desktop fullscreen), the display scaled
 * up by the largest whole factor that fits, nearest pixel: a 480x270 display
 * fills a 1920x1080 monitor at 4x. The display's resolution stays what it was
 * made with; the mouse still lands in its coordinates. After sdl_hal_init().
 */
void sdl_hal_fullscreen(lv_display_t * disp);

/**
 * Hi-res: the display takes the window's own pixels. Fullscreen, the window
 * covers the monitor and the display gets its resolution (with force_4x3, the
 * centred 4:3 part of it, the rest black); windowed, the window can be resized
 * and the display follows it (hires/PcHires.cpp). After sdl_hal_init().
 */
void sdl_hal_hires(lv_display_t * disp, bool fullscreen, bool force_4x3);

/**
 * Between the whole monitor and the window, while running (hi-res only): the
 * display follows the new size (hires/PcHires.cpp).
 */
void sdl_hal_hires_fullscreen(lv_display_t * disp, bool on);

/**********************
 *      MACROS
 **********************/

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*LV_VSCODE_HAL_H*/
