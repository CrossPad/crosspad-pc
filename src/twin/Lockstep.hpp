#pragma once
/**
 * @file Lockstep.hpp
 * @brief This CrossPad shows what a real one shows, from that one's inputs.
 *
 * The board's firmware sends what its LVGL read, where it read it, stamped
 * with its lv_tick (crosspad-gui twin/twin_mirror.h, SysEx F0 7D 1F 09): the
 * touch panel and the encoder, one frame per LVGL read, the pads as they enter
 * the PadManager, the power button's resolved gesture, and clock frames. Here
 * LVGL's time is the board's: it never runs past the last tick the board
 * vouched for, the indevs are read only when a frame says the board read them
 * -- at that frame's tick, with that frame's data -- and every timer due
 * before it runs first. Same firmware, same inputs, same times: the same
 * screen. Nothing of the screen itself travels. TWIN_STATE
 * (twin/twin_state.h, the same code on both sides) is the safety net: the
 * link asks the board every second and hands the answer to check(), which
 * puts the app, the focus and the scroll back when they stayed apart on a
 * screen at rest. An app may send its own state too (twin/app_feed.h).
 *
 * The browser twin (src/wasm/) and the desktop view (Follow.cpp) both run on
 * this; what carries the bytes is theirs.
 */
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>

#include "lvgl/lvgl.h"
#include "crosspad-gui/platform/IGuiPlatform.h"

namespace twin {

/** Takes over lv_tick, and the two indevs while in lockstep; before a gesture
 *  recogniser wraps the pointer, as on the board. @p viewOnly: this process is
 *  nothing but a view, out of lockstep too, and takes no input of its own.
 *  LVGL task. */
void attach(lv_indev_t* pointer, lv_indev_t* encoder, bool viewOnly = false);
/** Where the CrossPad's panel lies on this display: 0,0 unless its body is
 *  drawn round it. */
void setOrigin(int32_t x, int32_t y);
/** Built from other sources than the board: the widget tree is then not the
 *  same by itself, and only the app, the settings, the focus and the scroll
 *  are put right. */
void setSameSources(bool same);

/** A frame F0 7D 1F 09 ... F7, as it arrived. Any thread. */
void frame(const uint8_t* d, size_t n);
/** The board's TWIN_STATE reply, compared by the next poll(). Any thread. */
void check(const std::string& reply);
/** The settings stayed apart from the board's: fetch them (TWIN_SETTINGS) and
 *  hand them to settings() ("" when that failed). Any thread. */
bool wantSettings();
void settings(const std::string& text);

/** The LVGL task's loop: everything that arrived, applied. True in lockstep. */
bool poll();
bool locked();
/** What the app in front shows has come only now (a kit, the card's list): it is
 *  built again, and goes where the board's is. LVGL task. */
void reopen();
/** This side has just been put somewhere: the next check at once. */
bool wantCheck();

/** Opens the app of that name ("-": the launcher) in the launcher style
 *  @p launcher (0 grid, 1 list, 2 pad map; -1: as it is). LVGL task. */
void openApp(const std::string& name, int launcher);
/** The app in front, "-" on the launcher. LVGL task. */
std::string appName();

/** A pad let go, as the board's firmware has it. */
void padRelease(uint8_t pad);

/** The board's tick of the picture shown now; 0 when not in lockstep. */
uint32_t boardTick();
/** Time stops at this board tick, every input up to it applied, until resume():
 *  for a picture of exactly that moment (the control port's shot_at). */
void holdAt(uint32_t boardTick);
bool held();
void resume();
/** This side's own TWIN_STATE line. LVGL task. */
std::string state();
/** Counters, as JSON. */
std::string stats();
/** time() on the board: its wall clock, moved on by lv_tick. False: unknown. */
bool boardTime(time_t* out);

/* What the board reported last (TWIN_STATE); false before that. */
bool heap(uint8_t* ramPct, uint8_t* psramPct);
bool audioRoute(crosspad_gui::AudioRouteState* out);
bool stmConfig();

/** What is followed is a CrossPad, not a simulator playing one: Settings has the
 *  CrossPad's pages then, row for row. Always so in the browser. */
bool realBoard();
void setRealBoard(bool real);

} // namespace twin
