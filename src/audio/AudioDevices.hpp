/**
 * @file AudioDevices.hpp
 * @brief The sound cards and sound-server sinks behind OUT 1/2, OUT 3/4,
 *        IN 1/2 and IN 3/4: what each slot is open on, the lists to pick
 *        from, and what happens when a device goes away.
 *
 * Nothing here knows of a window: a slot that changes is told to one listener.
 * Everything that opens a device or lists them blocks (100-500 ms), so never
 * on the LVGL thread.
 */
#pragma once

#include "audio/PcAudio.hpp"
#include "audio/PcAudioInput.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace crosspad_pc { class PcAudioModule; }

namespace audio_devices {

constexpr int kSlots = 2;

PcAudioOutput& outputOf(int slot);
PcAudioInput&  inputOf(int slot);

/// Open the saved picks, or the defaults, for an engine at @p engineRate, and
/// make CrossPad's virtual sinks.
void open(uint32_t engineRate);

/// Mirror OUT 1/2 to the virtual source "CrossPad Out" (PipeWire).
void startTap(crosspad_pc::PcAudioModule& module, uint32_t sampleRate);

/// Close everything and give the system its default sink back.
void shutdown(crosspad_pc::PcAudioModule& module);

/// The picks a slot offers, "(None)" first, listed anew.
std::vector<std::string> refreshOutUiCache();
std::vector<std::string> refreshInUiCache();

/// Open the pick of this label ("" = nothing) on a slot; true when the slot is
/// connected afterwards, @p outLabel what it then plays or hears.
bool appAudioOutSelect(int slot, const std::string& label, std::string& outLabel);
bool appAudioInSelect(int slot, const std::string& label, std::string& outLabel);
/// The same by the position in the last list.
bool appAudioOutSelectIdx(int slot, int uiIndex, std::string& outLabel);
bool appAudioInSelectIdx(int slot, int uiIndex, std::string& outLabel);

struct SlotView { bool connected; std::string label; };
SlotView slotView(bool isOut, int slot);

/// Told on any thread when a slot changes on its own.
using SlotChanged = void (*)(bool isOut, int slot, bool connected, std::string label);
void setOnSlotChanged(SlotChanged cb);

/// Every couple of seconds: reopen what died, go back to a pick that works again.
void routeWatchStart();

/// Called some 60 times a second: says when a ring between two clocks ran dry
/// or overflowed.
void checkHealth(crosspad_pc::PcAudioModule& module);

} // namespace audio_devices
