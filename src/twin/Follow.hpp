#pragma once
/**
 * @file Follow.hpp
 * @brief The view of a connected CrossPad: `CrossPad --follow [port]`.
 *
 * A process of its own, with its own window (or, with --fullscreen, the whole
 * monitor) in the panel's 4:3, at the display's own pixels. It takes the
 * board's inputs (Lockstep.hpp) and its apps' states (twin/app_feed.h); the
 * person's go to the board first (Control.hpp). It opens no sound card, serial port or radio; keeps its settings,
 * which are the board's, in <profile>/follow. A lost CrossPad is said on the
 * picture and picked up again when it is back.
 *
 * A window unless --fullscreen; F11 switches, Escape closes. With --lcd the
 * window is the panel's 320x240, pixel for pixel.
 */
#include <cstddef>
#include <cstdint>
#include <string>

#include "lvgl/lvgl.h"

namespace twin_view {

#ifdef __EMSCRIPTEN__
inline bool active() { return false; }   // the browser's twin is not one
#else

/// `--follow [port]`: part of the MIDI port's name (the first CrossPad without
/// it), or tcp:<host>:<port>. `--auto`: a view when a CrossPad is connected now. Sets the process up; before anything else runs.
void parseArgs(int argc, char** argv);
/// This process is a view.
bool active();
/// A view takes commands (RemoteControl) only on a port of its own.
bool controlPort();

/// LVGL task, once the launcher is there and before the swipes are attached.
void attach(lv_display_t* disp);
/// Every pass of the LVGL task's loop.
void poll();
/// Escape: out of the fullscreen, then out of the program.
void escape();

/// Tab: all of the CrossPad, or its screen alone. Kept for the next time; the
/// view starts again in it.
void switchLook();

/// This window becomes the simulator, or a view of the connected CrossPad: the program starts again as it.
void toSimulator();
void toView();
/// While one lives the environment is the one this program was started with, for a program started in its place.
struct AsStarted {
    AsStarted();
    ~AsStarted();
};

/// Opens a view in a process of its own (Settings), or says that one is open.
void open();
/// Windows, where a MIDI port serves one program: a view is open, in any
/// process, and wants the CrossPad's. False elsewhere.
bool needsMidiPort();
/// A message from the CrossPad the simulator holds. When it is "show me on the
/// computer" (twin_mirror.h) a view opens, unless one is open or the last one
/// was asked for a moment ago: a device that keeps asking does not open one
/// window after another. LVGL thread.
void request(const uint8_t* d, size_t n);

/// How the view is doing, as JSON (the control port's `twin`).
std::string status();

#endif

} // namespace twin_view
