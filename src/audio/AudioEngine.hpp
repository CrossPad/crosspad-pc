/**
 * @file AudioEngine.hpp
 * @brief CrossPad's sound: the FM synth, the sampler, the pitched instrument,
 *        the mixer, the sequencer and the song engine on one audio module.
 *
 * No window and no sound card in here: the module's outputs are whoever calls
 * setOutputDevice() on it, or whoever pulls its process().
 */
#pragma once

#include "audio/PcAudioModule.hpp"

#include <crosspad-sampler/logic/kit_gate.hpp>

#include <cstdint>

namespace audio_engine {

/// The module, its outputs to be set before start().
crosspad_pc::PcAudioModule& module();

/// Build the engines and the mixer, register them with the platform services
/// and start rendering at @p sampleRate. After pc_platform_init(), once.
void start(uint32_t sampleRate, const crosspad_sampler::KitGateHost& kits);

} // namespace audio_engine
