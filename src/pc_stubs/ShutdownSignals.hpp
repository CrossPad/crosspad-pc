/**
 * @file ShutdownSignals.hpp
 * @brief SIGINT / SIGTERM end the simulator as its window's close does.
 */
#pragma once

/// Before any thread exists (first thing in main()). SIGINT and SIGTERM then
/// call crosspad_app_quit(); a second one ends the process at once, and so
/// does one the LVGL thread has not answered in a few seconds, after
/// crosspad_app_shutdown() -- the desktop's default sink back, CrossPad's
/// sinks and nodes gone. SIGPIPE is ignored: a control-port client that hangs
/// up must not take the simulator with it.
void pc_install_shutdown_signals();

/// The last thing main() does: by the signal that asked for it, as the shell
/// and a supervisor expect, else with @p code. No destructors: what waits for
/// the network or a device may still run.
[[noreturn]] void pc_end_process(int code);
