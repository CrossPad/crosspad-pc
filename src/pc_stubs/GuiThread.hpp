/**
 * @file GuiThread.hpp
 * @brief The one thread LVGL runs on, and a way onto it from any other.
 *
 * LVGL is built without an OS layer (LV_USE_OS = LV_OS_NONE) and with its own
 * allocator, so nothing in it may be called from a second thread -- not even
 * lv_async_call(), which allocates a timer and links it into the timer list.
 * The RtMidi and SimpleBLE callbacks, the audio devices' threads and the
 * tasks all have something to show: from there it would corrupt LVGL's heap,
 * and crash somewhere later.
 *
 * post() is lv_async_call() for every thread. On Linux and macOS lv_async_call
 * itself is defined here (CMakeLists.txt renames LVGL's), so the calls
 * crosspad-gui and the apps make themselves come through here too.
 */
#pragma once

#include "lvgl/lvgl.h"

#include <functional>

namespace pc_gui {

/// The calling thread is the LVGL thread from now on. Once, after lv_init().
void bindThread();

/// True on the thread bindThread() was called on.
bool onGuiThread();

/// Run @p cb(@p user) on the LVGL thread: lv_async_call() there, queued for
/// the next runPosted() from anywhere else.
void post(lv_async_cb_t cb, void* user);

/// The same for a closure, with what it captured.
void post(std::function<void()> fn);

/// Run @p fn on a thread of its own: what blocks on a device or the network.
/// The browser has no threads; there it runs at once.
void background(std::function<void()> fn);

/// The LVGL thread's loop, each pass: what the other threads posted, in order.
void runPosted();

/// The loop's sleep between two passes: @p ms, or until the next wake().
void sleep(uint32_t ms);

/// End that sleep, or the next one if the loop is not asleep. From any thread.
void wake();

} // namespace pc_gui
