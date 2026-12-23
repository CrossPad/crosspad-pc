// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file PcSamplerPort.hpp
 * @brief Everything the crosspad-sampler app needs from this platform.
 *
 * The desktop counterpart of the board's sampler glue in platform-idf's
 * `main/gui/gui.cpp`: the same callback table over the same engine, core's
 * `crosspad::SamplerEngine` (PcSamplerEngine here, SamplerEnginePort there).
 * It also owns the one thing the simulator had no equivalent of at all — an
 * `IKitManager`. The
 * kit-selector gate in front of an app that needs a kit is crosspad-sampler's
 * (`crosspad-sampler/logic/kit_gate.hpp`), as on the board.
 */

#include <string>
#include <vector>

namespace crosspad { class IAudioNode; }
namespace crosspad_sampler { struct KitGateHost; }

namespace crosspad_pc {

/// Bring up the engine, register the kit manager, install the sampler's
/// platform callbacks (with the kit gate on @p gate) and make it the system
/// instrument.
/// @return the generator node to register with the mixer or audio module.
crosspad::IAudioNode* sampler_port_init(const crosspad_sampler::KitGateHost& gate);

/// Point storage at the folder mounted as the virtual SD card (empty when it
/// is unmounted) and rescan for kits. Safe to call before sampler_port_init();
/// the path is remembered and applied when the engine comes up.
void sampler_port_set_sdcard(const std::string& root);

/// Load kit @p kitId of the kit list on the kit loader's worker.
void sampler_port_load_kit(int kitId);

/// No kit current: every pad's samples wiped, its pitched bank gone (unless an
/// app holds the pitched engine) and the pads' colours cleared.
void sampler_port_unload_kit();

/// A view of a CrossPad: that one's kit, by its path on the card ("" for
/// none). One this card has not got shows with its name and empty pads. False:
/// a load is running, ask again.
bool sampler_port_follow_kit(const std::string& path, const std::string& name);
bool sampler_port_kit_on_card(const std::string& path);
/// What came to that card, or went, while it is shown. A kit's path is its kit.json's.
/// kit_came: false when the list has no room for it; a rescan finds it (sampler_port_set_sdcard()).
bool sampler_port_kit_came(const std::string& path);
void sampler_port_kit_gone(const std::string& path);
/// The current kit again as the card has it, when that is not what it is here; @p waves: its samples
/// changed. False: not now, ask again.
bool sampler_port_refresh_kit(bool waves);
/// The current kit with the edits of a draft (crosspad/live/StateFeed.hpp kDraft): unsaved here too.
bool sampler_port_take_draft();
/// The samples of the current kit that are not in its folder, by their place on the card.
std::vector<std::string> sampler_port_samples_elsewhere();

} // namespace crosspad_pc
