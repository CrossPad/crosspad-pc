/**
 * @file AudioEngine.cpp
 * @brief See AudioEngine.hpp.
 */

#include "AudioEngine.hpp"

#include "audio/AudioDevices.hpp"
#include "audio/sampler/PcInstrumentHost.hpp"
#include "audio/sampler/PcPitchedPort.hpp"
#include "audio/sampler/PcSamplerEngine.hpp"
#include "audio/sampler/PcSamplerPort.hpp"
#include "pc_stubs/pc_platform.h"
#include "synth/MlPianoSynth.hpp"

#include "crosspad/audio/SynthEngineNode.hpp"
#include "crosspad/instrument/PitchedInstrument.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"

#include <ml_fm.h>

#include <cstdio>
#include <string>

#if __has_include("crosspad-mixer/AudioMixerEngine.hpp")
#include "audio/PcFxBus.hpp"
#include "crosspad-mixer/AudioMixerEngine.hpp"
#include "sampletools/PcSampleToolsPort.hpp"
#include "sequencer/PcSequencer.hpp"
#include "song/PcSongEnginePort.hpp"
#define HAS_MIXER 1
#endif

static MlPianoSynth fmSynth;
static crosspad_pc::PcAudioModule s_audioModule;
static crosspad::SynthEngineNode s_synthNode;
// Owned by the sampler port; null when the engine failed to start.
static crosspad::IAudioNode* s_samplerNode = nullptr;
// The second sample engine: one PitchedInstrument, silent until a kit whose
// kit.json says "engine": "pitched" is loaded.
static crosspad::IAudioNode* s_pitchedNode = nullptr;

#ifdef HAS_MIXER
#include "crosspad/audio/AudioInputNode.hpp"
#include "pc_stubs/pc_platform.h"
static AudioMixerEngine s_mixerEngine;
// Adapters registered as mixer channels in IN1, IN2, SYNTH order so
// MixerInput::IN1=0, IN2=1, SYNTH=2 stay valid against the dynamic API.
// The indexed getter form picks up hot-swapped virtual inputs every cycle;
// the sample tools' getter hands every block read to them as well.
static crosspad::AudioInputNode s_in1Node{&crosspad_pc::sample_tools_input, 0, "Input 1"};
static crosspad::AudioInputNode s_in2Node{&crosspad_pc::sample_tools_input, 1, "Input 2"};
static crosspad::SynthEngineNode s_mixerSynthNode;
/// The capture bus after every render: a bounce's, and a PADS take's.
static void capture_tap(const float* bus, uint32_t frames) {
    crosspad_pc::song_engine_rt_capture(bus, frames);
    crosspad_pc::sample_tools_rt_bus(bus, frames);
}
#endif

static std::string getMixerStatePath() {
    const char* dir = pc_platform_get_profile_dir();
    return std::string(dir) + "/mixer_state.json";
}

#ifdef HAS_MIXER
AudioMixerEngine& getMixerEngine()
{
    return s_mixerEngine;
}
#endif

void pc_platform_save_mixer_state()
{
#ifdef HAS_MIXER
    s_mixerEngine.saveState(getMixerStatePath());
#endif
}

namespace audio_engine {

crosspad_pc::PcAudioModule& module() { return s_audioModule; }

void start(uint32_t sampleRate, const crosspad_sampler::KitGateHost& kits)
{
    fmSynth.setSampleRate(sampleRate);
    fmSynth.init();
    crosspad::getPlatformServices().setSynthEngine(&fmSynth);

#ifdef HAS_MIXER
    // Mixer engine setup: 2 outputs (OUT1, OUT2) at the active SR/frameCount.
    // mixerSr also feeds the pitched engine below — both have to render at
    // the same rate the mixer was set up with.
    const uint32_t mixerSr = sampleRate;
    {
        auto* settings = crosspad::CrosspadSettings::getInstance();
        const uint32_t mixerFrames = settings ? settings->audioEngine.frameCount : 256;
        s_mixerEngine.setup(mixerFrames < 128 ? 128 : mixerFrames, mixerSr,
                            crosspad_pc::PcAudioModule::NUM_BUSES);
    }
    s_mixerEngine.setDefaults();

#ifdef CROSSPAD_BOARD_FIRMWARE
    /* The board's desk, in its order and under its names (platform-idf
     * crosspad-platform-idf/CrosspadPlatform.cpp): the Mixer lists and files
     * channels by both. No host plays into a simulator: the USB channel is
     * there, silent. */
    static crosspad::AudioInputNode s_usbNode{static_cast<crosspad::IAudioInput*>(nullptr), "USB"};
    s_samplerNode = crosspad_pc::sampler_port_init(kits);
    if (s_samplerNode) {
        const auto ch = s_mixerEngine.addChannel(s_samplerNode, "Sampler");
        for (uint8_t o = 0; o < crosspad_pc::PcAudioModule::NUM_BUSES; ++o) s_mixerEngine.setRouteEnabled(ch, o, true);
    }
    s_pitchedNode = crosspad_pc::pitched_port_init(mixerSr);
    if (s_pitchedNode) {
        const auto ch = s_mixerEngine.addChannel(s_pitchedNode, "Pitched");
        for (uint8_t o = 0; o < crosspad_pc::PcAudioModule::NUM_BUSES; ++o) s_mixerEngine.setRouteEnabled(ch, o, true);
    }
    const auto chUsb = s_mixerEngine.addChannel(&s_usbNode, "USB");
    for (uint8_t o = 0; o < crosspad_pc::PcAudioModule::NUM_OUTPUTS; ++o) s_mixerEngine.setRouteEnabled(chUsb, o, true);
    crosspad_pc::sequencer_init(s_mixerEngine, crosspad_pc::PcAudioModule::NUM_OUTPUTS);
    const auto chIn1 = s_mixerEngine.addChannel(&s_in1Node, "IN1");
    const auto chIn2 = s_mixerEngine.addChannel(&s_in2Node, "IN2");
    crosspad_pc::fx_bus_init(s_mixerEngine, chIn1, chIn2, chUsb, crosspad_pc::PcAudioModule::CAPTURE_BUS);
    s_mixerEngine.setOutputName(0, "Out 1/2");
    s_mixerEngine.setOutputName(1, "Out 3/4");
    s_mixerEngine.setOutputName(crosspad_pc::PcAudioModule::CAPTURE_BUS, "USB rec");
    s_mixerEngine.setOutputHeard(crosspad_pc::PcAudioModule::CAPTURE_BUS, false);
#else
    // Register predefined PC channels in IN1=0, IN2=1, SYNTH=2 order.
    s_mixerSynthNode.setEngine(&fmSynth);
    const auto chIn1 = s_mixerEngine.addChannel(&s_in1Node, "Input 1");
    const auto chIn2 = s_mixerEngine.addChannel(&s_in2Node, "Input 2");
    crosspad_pc::fx_bus_init(s_mixerEngine, chIn1, chIn2, kMixerInvalidChannelId,
                             crosspad_pc::PcAudioModule::CAPTURE_BUS);
    s_mixerEngine.addChannel(&s_mixerSynthNode, "Synth");
    // Default routing: SYNTH → OUT1 (matches legacy behavior).
    s_mixerEngine.setRouteEnabled(MixerInput::SYNTH, MixerOutput::OUT1, true);

    // The sampler joins as a fourth channel, after the three whose indices
    // MixerInput::IN1/IN2/SYNTH pin down. Registered before loadState() so a
    // saved routing for it is applied rather than dropped — loadState only
    // patches slots that already exist.
    s_samplerNode = crosspad_pc::sampler_port_init(kits);
    if (s_samplerNode) {
        s_mixerEngine.addChannel(s_samplerNode, "Sampler");
        s_mixerEngine.setRouteEnabled(static_cast<MixerInput>(3), MixerOutput::OUT1, true);
    }

    // The pitched engine joins as a fifth channel, on the same terms as the
    // sampler: registered before loadState() so a saved routing for it is
    // applied rather than dropped — loadState only patches slots that
    // already exist.
    s_pitchedNode = crosspad_pc::pitched_port_init(mixerSr);
    if (s_pitchedNode) {
        s_mixerEngine.addChannel(s_pitchedNode, "Pitched");
        s_mixerEngine.setRouteEnabled(static_cast<MixerInput>(4), MixerOutput::OUT1, true);
    }

    // The click and the pattern sequencer ride the mixer, as on the board,
    // and so does the song engine that plays clips and bounces scenes.
    crosspad_pc::sequencer_init(s_mixerEngine, crosspad_pc::PcAudioModule::NUM_OUTPUTS);
#endif
    crosspad_pc::song_engine_init(s_mixerEngine, crosspad_pc::PcAudioModule::NUM_OUTPUTS,
                                  crosspad_pc::PcAudioModule::CAPTURE_BUS);
    // The Recorder's and the Slicer's: takes, auditions, kits from a loop.
    crosspad_pc::sample_tools_init(s_mixerEngine, crosspad_pc::PcAudioModule::NUM_OUTPUTS);

    // Load mixer state AFTER channel slots exist so saved per-channel routing
    // applies; loadState only patches existing slots, never creates them.
    s_mixerEngine.loadState(getMixerStatePath());

#ifndef CROSSPAD_BOARD_FIRMWARE   /* the board's desk names and routes its own */
    // The pads alone on the capture bus a bounce records, whatever an older
    // saved state (two outputs) said about routes it did not know.
    s_mixerEngine.setOutputName(0, "OUT 1/2");   // as the sockets are called
    s_mixerEngine.setOutputName(1, "OUT 3/4");
    s_mixerEngine.setOutputName(crosspad_pc::PcAudioModule::CAPTURE_BUS, "Rec (pads)");
    if (s_samplerNode) {
        s_mixerEngine.setRouteEnabled(static_cast<MixerInput>(3),
                                      static_cast<MixerOutput>(crosspad_pc::PcAudioModule::CAPTURE_BUS), true);
    }
    if (s_pitchedNode) {
        s_mixerEngine.setRouteEnabled(static_cast<MixerInput>(4),
                                      static_cast<MixerOutput>(crosspad_pc::PcAudioModule::CAPTURE_BUS), true);
    }
#endif

    // Engine-level state-changed sink — MixerApp.cpp (cross-platform) calls
    // notifyStateChanged() after every GUI mutation; this hook flushes to disk.
    s_mixerEngine.setStateChangedCallback([]() {
        s_mixerEngine.saveState(getMixerStatePath());
    });
#endif

    // ── Audio module pipeline (float bus + node chain or mixer override) ──
    // When HAS_MIXER, the AudioMixerEngine is plugged in as a sync renderer
    // (no separate mixer thread) — single-writer to OUT1/OUT2, single FmSynth
    // call site, eliminates the distortion seen with parallel mixer + audio
    // threads.
    {
        auto* settings = crosspad::CrosspadSettings::getInstance();
        crosspad::AudioModuleConfig cfg;
        cfg.sampleRate   = sampleRate;
        // PC: floor at 128 so the audio thread always generates enough per call
        // to keep RtAudio's async-callback ringbuffer fed. Below that we'd see
        // underrun-driven distortion. Embedded I2S keeps lower values OK because
        // its blocking write provides natural backpressure.
        {
            uint32_t userFrames = settings ? settings->audioEngine.frameCount : 256;
            cfg.frameCount = userFrames < 128 ? 128 : userFrames;
            if (cfg.frameCount != userFrames) {
                printf("[PcAudioModule] frameCount %u clamped to %u (RtAudio min)\n",
                       userFrames, cfg.frameCount);
            }
        }
        cfg.channelCount = 2;
        cfg.streamCount  = 2;
        s_audioModule.setup(cfg);
#ifdef HAS_MIXER
        s_audioModule.setMixerEngine(&s_mixerEngine);
        s_audioModule.setCaptureTap(capture_tap);
#else
        s_synthNode.setEngine(&fmSynth);
        s_audioModule.addNode(&s_synthNode);
        // Without the mixer component the sampler is a plain generator on the
        // node chain; it is brought up here because there is no addChannel().
        s_samplerNode = crosspad_pc::sampler_port_init(kits);
        if (s_samplerNode) s_audioModule.addNode(s_samplerNode);
        s_pitchedNode = crosspad_pc::pitched_port_init(cfg.sampleRate);
        if (s_pitchedNode) s_audioModule.addNode(s_pitchedNode);
#endif
        crosspad::getPlatformServices().setAudioModule(&s_audioModule);
        // Apps borrow the pitched engine through it (an Arrange Pitch track, a
        // song's instrument): after the sampler and the pitched engine.
        crosspad_pc::instrument_host_init();
        s_audioModule.start();
        PcMeters meters;
        meters.voices = [] {
            return (unsigned)crosspad_pc::native_sampler_voices() +
                   (unsigned)crosspad_pc::pitched_port_instrument().soundingVoices() +
                   (unsigned)FmSynth_SoundingVoices();
        };
        /* What was heard: a ring ran dry. A late pass alone the ring covers. */
        static const auto missedBlocks = [] {
            return (audio_devices::outputOf(0).isOpen() ? audio_devices::outputOf(0).diagRingShortfalls_.load() : 0) +
                   (audio_devices::outputOf(1).isOpen() ? audio_devices::outputOf(1).diagRingShortfalls_.load() : 0);
        };
        meters.dspLoad = [](unsigned* avgPct, unsigned* gaps) {
            static uint32_t cycles = 0;
            static uint64_t busyUs = 0;
            const uint32_t c = s_audioModule.diagCycles_.load();
            const uint64_t b = s_audioModule.diagProcessUsSum_.load();
            const uint64_t blocksUs = (uint64_t)(c - cycles) * s_audioModule.getConfig().frameCount *
                                      1000000u / s_audioModule.getConfig().sampleRate;
            *avgPct = blocksUs ? (unsigned)(((b - busyUs) * 100 + blocksUs / 2) / blocksUs) : 0;
            *gaps = missedBlocks();
            cycles = c;
            busyUs = b;
            return true;
        };
        meters.dspPeak = [](unsigned* peakPct, unsigned* gaps) {
            const uint64_t blockUs = (uint64_t)s_audioModule.getConfig().frameCount * 1000000u /
                                     s_audioModule.getConfig().sampleRate;
            const uint64_t busyUs = s_audioModule.diagProcessUsMax_.exchange(0);
            *peakPct = blockUs ? (unsigned)((busyUs * 100 + blockUs / 2) / blockUs) : 0;
            *gaps = missedBlocks();
            return true;
        };
        pc_platform_set_meters(meters);

    }
}

} // namespace audio_engine
