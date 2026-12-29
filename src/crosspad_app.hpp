#pragma once

/**
 * @file crosspad_app.hpp
 * @brief The simulator from its first screen to its end.
 *
 * Initializes platform stubs, STM32 emulator window, MIDI, audio,
 * styles, app registry, and loads the launcher screen.
 */

#include "crosspad/live/LiveState.hpp"
#include <string>

#include "lvgl/lvgl.h"

class PcUart;

/// Start the boot on the LVGL thread, after lv_init() + sdl_hal_init(): the
/// device body and the boot splash at once, the devices on a worker task
/// behind it. Returns without waiting for them; crosspad_app_tick() does
/// the rest.
void crosspad_app_init();

/// One pass of the LVGL thread's loop: lv_timer_handler(), and the boot's
/// remaining steps as they come due (the launcher once the devices are up,
/// the splash's exit once it has played). True on the one pass that built
/// the launcher -- from then on the simulator is up.
bool crosspad_app_tick();

/**
 * @brief The display is the board's LCD alone (320x240, the GUI on the active
 *        screen as on the board), with no device body around it. Set before
 *        the display is made (main.cpp: --lcd). The browser twin of a
 *        board runs this way, so LVGL sees exactly the board's display: the
 *        default theme's sizes, scroll timings and dropdown placement all
 *        follow the display's resolution.
 */
void crosspad_app_set_lcd_only(bool on);
bool crosspad_app_lcd_only();

/**
 * @brief --fullscreen: the LCD alone over the whole monitor (implies lcd-only).
 *        Its display is 16:9 (480x270, CROSSPAD_FULLSCREEN_RES) unless the
 *        saved "force 4:3" preference asks for the board's 320x240.
 */
void crosspad_app_set_fullscreen(bool on);
bool crosspad_app_fullscreen();
/**
 * @brief --hires (with --lcd or --fullscreen): the display has the window's or
 *        the monitor's own pixels and the UI is drawn at that scale
 *        (crosspad-gui's cp_scale.h, src/hires/): sharp at any size. A
 *        windowed run's window can be resized.
 */
void crosspad_app_set_hires(bool on);
bool crosspad_app_hires();
/// The UI scale changes: crosspad_app_teardown_ui() closes the app in front
/// and takes the screens down, and crosspad_app_rebuild_ui() builds the
/// styles, the main screen and that app again. The app starts anew: its page,
/// scroll position and focus are not kept. Nothing before the boot has
/// finished.
void crosspad_app_teardown_ui();
void crosspad_app_rebuild_ui();
/// The saved "force 4:3" (device_preferences.json, fullscreen_4x3); readable
/// before the display is made.
bool crosspad_app_fullscreen_4x3();
/// Saves it. A fullscreen run applies it: at once with --hires, else by
/// restarting the simulator.
void crosspad_app_set_fullscreen_4x3(bool on);
/// The saved "board layout" (device_preferences.json, hires_board): with
/// --hires the display is the board's 320x240 times the UI scale, windowed
/// and fullscreen, centred with bars round it -- every screen laid out as on
/// the CrossPad, only larger. Applied at once (hires/PcHires.cpp).
bool crosspad_app_hires_board();
void crosspad_app_set_hires_board(bool on);

/// F11, Settings > Window: between the whole monitor and a window (--lcd and
/// --fullscreen; nothing with the device body). At once with --hires, else by
/// restarting the simulator. On the LVGL thread.
void crosspad_app_toggle_fullscreen();

/// The drawn knob, turned and pushed as a CrossPad's was (a view of one).
void crosspad_app_show_knob(int steps, bool down);
/// ... and its USB cable.
void crosspad_app_show_usb(bool in, const std::string& name);

/// The folder that is the SD card from now on, "" for none; the kits are read anew. Not saved. LVGL thread.
void crosspad_app_mount_card(const std::string& folder);

/** The container apps are started in (the launcher's app area). */
lv_obj_t* crosspad_app_container();

/// End the simulator: the LVGL loop stops, the tasks end, crosspad_app_shutdown()
/// runs and the process exits with @p code; without them after 5 s. Returns at
/// once. From any thread.
void crosspad_app_quit(int code = 0);
bool crosspad_app_quitting();
int crosspad_app_quit_code();

/// Release platform resources that must be cleaned up before exit
/// (virtual audio sinks, RtAudio streams, etc.). From any thread and from
/// atexit, never from a signal handler (it locks, allocates and talks to
/// PipeWire); idempotent.
void crosspad_app_shutdown();

/// Return to the launcher main screen (destroys running app, reloads launcher)
void crosspad_app_go_home();
/// Whether the kit's screens have a top bar (a game's have the whole panel) and
/// which apps they offer: a view takes both from the CrossPad it shows. Builds
/// the home screen again when either differs.
void crosspad_app_set_layout(bool topBar, const crosspad::live::Apps& apps);

/// Rebuild the launcher from the app registry, so an app registered after
/// the boot gets its tile. LVGL thread only. It destroys the running app:
/// call it from the launcher, never from inside an app.
void crosspad_app_refresh_apps();

/// Open the app with this launcher name (case-insensitive) as a tap on its
/// tile does. False when no app has that name. LVGL thread.
bool crosspad_app_start(const char* name);

/// Update the status bar icon showing which pad logic is currently active
void crosspad_app_update_pad_icon();

/// Access the global PcUart instance (virtual USB/UART)
PcUart& pc_platform_get_uart();
