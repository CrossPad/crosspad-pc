/**
 * @file AudioDevices.hpp
 * @brief The sound cards and sound-server sinks behind OUT 1/2, OUT 3/4,
 *        IN 1/2 and IN 3/4: what each slot is open on, the lists to pick
 *        from, and what happens when a device goes away.
 *
 * Nothing here knows of a window: a slot that changes is told to one listener.
 * Everything that opens or lists devices blocks (100-500 ms): never on the
 * LVGL thread.
 */
#pragma once

#include "audio/PcAudio.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace crosspad_pc { class PcAudioModule; }

namespace audio_devices {

constexpr int kSlots = 2;

PcAudioOutput& output(int slot);

/// Open the saved picks, or the defaults, for an engine at @p engineRate, and
/// make CrossPad's virtual sinks. Once.
void open(uint32_t engineRate);

/// Mirror OUT 1/2 to the virtual source "CrossPad Out" (PipeWire).
void startTap(crosspad_pc::PcAudioModule& module);

/// Close everything and give the system its default sink back.
void shutdown(crosspad_pc::PcAudioModule& module);

/// What the slots offer, "(None)" first.
struct Lists { std::vector<std::string> out, in; };
Lists list();

/// Open the pick a list calls @p label ("" = nothing) on a slot and save it.
/// A pick that will not open is refused: an output goes back to what it
/// played, so a bad pick never leaves it silent. True when the slot is
/// connected afterwards; @p shown is what it then plays or hears.
bool pick(bool isOut, int slot, const std::string& label, std::string& shown);
/// The same by the position in the last list.
bool pickIndex(bool isOut, int slot, int index, std::string& shown);

struct SlotView { bool connected; std::string label; };
SlotView view(bool isOut, int slot);

/// Told, on any thread, what a slot plays or hears when that changes.
using SlotChanged = void (*)(bool isOut, int slot, const SlotView& now);
void setOnSlotChanged(SlotChanged cb);

/// Every couple of seconds: open again what died, go back to a pick that works
/// again.
void startWatch();

/// Called now and then: says when a ring between two clocks ran dry or
/// overflowed since the last time.
void checkHealth(const crosspad_pc::PcAudioModule& module);

} // namespace audio_devices
