#pragma once

/**
 * @file LauncherDemo.hpp
 * @brief The launcher firmware's home screen (crosspad-gui's
 *        launcher/launcher_home.h) with made-up firmwares, instead of the
 *        simulator's own home. A development build's only (CROSSPAD_DEV_BUILD),
 *        and not the browser's.
 *
 * bin/CrossPad --launcher-home[=<firmwares>[,<word>...]], 12 when no number is
 * given. The words, in any order:
 *   pads, shelf, list                the view that is stored (else none is)
 *   names                            some with letters no font has, two of a name, very long ones
 *   from-firmware                    opened from a firmware: no countdown
 *   crashed, hung, low-power, damaged   the last firmware did not start
 *   off, checking, up-to-date, no-wifi, update, updates   the update line;
 *                                    without one: checking, 3 s later "update"
 *   download-connecting, -loading, -checking, -saving, -done, -failed,
 *            -loading-noted, -done-noted
 *                                    the download page, standing still there
 *
 * Every made-up network has the password groove123. Updates "download" in 7 s;
 * that of REPS fails once.
 *
 * What is chosen is said in a toast and on stdout ("[launcher] start doom").
 * Icons are the kits' (config/fw_kits/icons) and those of the packages on the
 * card (scripts/launcher_shots.py makes such a card).
 */

namespace launcher_demo {

/// Implies --lcd. False: the words were not understood, and it said so.
bool parseArgs(int argc, char** argv);
bool active();
/// In place of the main screen, on the display's screen.
void open();

} // namespace launcher_demo
