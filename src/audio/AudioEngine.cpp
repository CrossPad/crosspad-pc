/**
 * @file AudioEngine.cpp
 * @brief See AudioEngine.hpp.
 */

#include "AudioEngine.hpp"

#include "audio/PcFxBus.hpp"
#include "audio/sampler/PcInstrumentHost.hpp"
#include "audio/sampler/PcPitchedPort.hpp"
#include "audio/sampler/PcSamplerEngine.hpp"
#include "audio/sampler/PcSamplerPort.hpp"
#include "pc_stubs/pc_platform.h"
#include "sampletools/PcSampleToolsPort.hpp"
#include "sequencer/PcSequencer.hpp"
#include "song/PcSongEnginePort.hpp"
#include "synth/MlPianoSynth.hpp"

#include "crosspad-mixer/AudioMixerEngine.hpp"
#include "crosspad/audio/AudioInputNode.hpp"
#include "crosspad/audio/SynthEngineNode.hpp"
#include "crosspad/instrument/PitchedInstrument.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"

#include <ml_fm.h>

#include <algorithm>
#include <cstdio>
#include <string>

using crosspad_pc::PcAudioModule;

static PcAudioModule    s_module;
static AudioMixerEngine s_mixer;
static MlPianoSynth     s_synth;

AudioMixerEngine& getMixerEngine() { return s_mixer; }

namespace audio_engine {

/// Blocks shorter than this and the outputs' rings are not kept fed: the
/// render thread sleeps on the system's timer, not on a DMA as the board's.
static constexpr uint32_t kMinFrames = 128;

PcAudioModule& module() { return s_module; }

static std::string mixerStatePath()
{
    return std::string(pc_platform_get_profile_dir()) + "/mixer_state.json";
}

/// Put @p node on the desk under @p name, sent to the first @p outputs buses.
static uint8_t channel(crosspad::IAudioNode* node, const char* name, uint8_t outputs)
{
    if (!node) return kMixerInvalidChannelId;   // its engine failed to start
    const uint8_t ch = s_mixer.addChannel(node, name);
    for (uint8_t o = 0; o < outputs; ++o) s_mixer.setRouteEnabled(ch, o, true);
    return ch;
}

/// The desk. A saved state names its channels by both order and name, and
/// loadState() only patches channels that exist: all of them, then the state.
static void buildMixer(uint32_t sampleRate, uint32_t frames, const crosspad_sampler::KitGateHost& kits)
{
    constexpr uint8_t kOutputs = PcAudioModule::NUM_OUTPUTS;
    constexpr uint8_t kCapture = PcAudioModule::CAPTURE_BUS;
    s_mixer.setup(frames, sampleRate, PcAudioModule::NUM_BUSES);
    s_mixer.setDefaults();

    // The inputs through the sample tools, which record them; whatever device
    // is on the slot is looked up every block.
#ifdef CROSSPAD_BOARD_FIRMWARE
    /* The board's desk, in its order and under its names (platform-idf
     * crosspad-platform-idf/CrosspadPlatform.cpp). No host plays into a
     * simulator: the USB channel is there, silent. */
    static crosspad::AudioInputNode s_usb{static_cast<crosspad::IAudioInput*>(nullptr), "USB"};
    static crosspad::AudioInputNode s_in1{&crosspad_pc::sample_tools_input, 0, "Input 1"};
    static crosspad::AudioInputNode s_in2{&crosspad_pc::sample_tools_input, 1, "Input 2"};
    channel(crosspad_pc::sampler_port_init(kits), "Sampler", PcAudioModule::NUM_BUSES);
    channel(crosspad_pc::pitched_port_init(sampleRate), "Pitched", PcAudioModule::NUM_BUSES);
    const auto usb = channel(&s_usb, "USB", kOutputs);
    crosspad_pc::sequencer_init(s_mixer, kOutputs);
    const auto in1 = channel(&s_in1, "IN1", 0), in2 = channel(&s_in2, "IN2", 0);
    crosspad_pc::fx_bus_init(s_mixer, in1, in2, usb, kCapture);
    s_mixer.setOutputName(0, "Out 1/2");
    s_mixer.setOutputName(1, "Out 3/4");
    s_mixer.setOutputName(kCapture, "USB rec");
    s_mixer.setOutputHeard(kCapture, false);
#else
    static crosspad::AudioInputNode s_in1{&crosspad_pc::sample_tools_input, 0, "Input 1"};
    static crosspad::AudioInputNode s_in2{&crosspad_pc::sample_tools_input, 1, "Input 2"};
    static crosspad::SynthEngineNode s_synthNode;
    s_synthNode.setEngine(&s_synth);
    const auto in1 = channel(&s_in1, "Input 1", 0), in2 = channel(&s_in2, "Input 2", 0);
    crosspad_pc::fx_bus_init(s_mixer, in1, in2, kMixerInvalidChannelId, kCapture);
    channel(&s_synthNode, "Synth", 1);
    const auto sampler = channel(crosspad_pc::sampler_port_init(kits), "Sampler", 1);
    const auto pitched = channel(crosspad_pc::pitched_port_init(sampleRate), "Pitched", 1);
    crosspad_pc::sequencer_init(s_mixer, kOutputs);
#endif
    crosspad_pc::song_engine_init(s_mixer, kOutputs, kCapture);
    crosspad_pc::sample_tools_init(s_mixer, kOutputs);

    s_mixer.loadState(mixerStatePath());

#ifndef CROSSPAD_BOARD_FIRMWARE   /* the board's desk names and routes its own */
    s_mixer.setOutputName(0, "OUT 1/2");   // as the sockets are called
    s_mixer.setOutputName(1, "OUT 3/4");
    s_mixer.setOutputName(kCapture, "Rec (pads)");
    // The pads alone on the bus a bounce records, whatever a state saved
    // before there was one says.
    for (const auto ch : {sampler, pitched})
        if (ch != kMixerInvalidChannelId) s_mixer.setRouteEnabled(ch, kCapture, true);
#endif
    s_mixer.setStateChangedCallback([] { s_mixer.saveState(mixerStatePath()); });
}

/// What the bars and the statistics show of the engine.
static PcMeters meters()
{
    PcMeters m;
    m.voices = [] {
        return (unsigned)crosspad_pc::native_sampler_voices() +
               (unsigned)crosspad_pc::pitched_port_instrument().soundingVoices() + (unsigned)FmSynth_SoundingVoices();
    };
    static const auto share = [](uint64_t busyUs, uint64_t passes) {
        const uint64_t us = passes * s_module.getConfig().frameCount * 1000000u / s_module.getConfig().sampleRate;
        return us ? (unsigned)((busyUs * 100 + us / 2) / us) : 0u;
    };
    m.dspLoad = [](unsigned* avgPct, unsigned* gaps) {
        static uint32_t passes = 0;
        static uint64_t busyUs = 0;
        const uint32_t p = s_module.diagCycles_.load();
        const uint64_t b = s_module.diagProcessUsSum_.load();
        *avgPct = share(b - busyUs, p - passes);
        *gaps = s_module.missedBlocks();
        passes = p;
        busyUs = b;
        return true;
    };
    m.dspPeak = [](unsigned* peakPct, unsigned* gaps) {
        *peakPct = share(s_module.diagProcessUsMax_.exchange(0), 1);
        *gaps = s_module.missedBlocks();
        return true;
    };
    return m;
}

void start(uint32_t sampleRate, const crosspad_sampler::KitGateHost& kits)
{
    auto& services = crosspad::getPlatformServices();
    auto* settings = crosspad::CrosspadSettings::getInstance();
    crosspad::AudioModuleConfig cfg;
    cfg.sampleRate   = sampleRate;
    cfg.frameCount   = std::max<uint32_t>(kMinFrames, settings ? settings->audioEngine.frameCount : 256);
    cfg.channelCount = 2;
    cfg.streamCount  = PcAudioModule::NUM_OUTPUTS;

    s_synth.setSampleRate(sampleRate);
    s_synth.init();
    services.setSynthEngine(&s_synth);
    buildMixer(sampleRate, cfg.frameCount, kits);

    s_module.setup(cfg);
    s_module.setMixerEngine(&s_mixer);
    s_module.setCaptureTap([](const float* bus, uint32_t frames) {
        crosspad_pc::song_engine_rt_capture(bus, frames);
        crosspad_pc::sample_tools_rt_bus(bus, frames);
    });
    services.setAudioModule(&s_module);
    // Apps borrow the pitched engine through it (an Arrange Pitch track, a
    // song's instrument): after the sampler and the pitched engine.
    crosspad_pc::instrument_host_init();
    s_module.start();
    pc_platform_set_meters(meters());
}

} // namespace audio_engine
