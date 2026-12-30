#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "audio_test_helpers.hpp"
#include "audio_test_stubs.hpp"

#include "audio/PcAudioModule.hpp"
#include <crosspad-mixer/AudioMixerEngine.hpp>
#include <crosspad/audio/AudioInputNode.hpp>
#include <crosspad/audio/IAudioNode.hpp>
#include <crosspad/audio/SynthEngineNode.hpp>
#include <crosspad/platform/PlatformServices.hpp>
#include <thread>
#include <chrono>

#include <vector>

using Catch::Matchers::WithinAbs;
using namespace crosspad_test;
using crosspad_pc::PcAudioModule;

namespace {

/// Test subclass that returns mock streams instead of PcRtAudioOutputStream.
/// Lets us drive process() without RtAudio devices.
class TestablePcAudioModule : public PcAudioModule {
public:
    crosspad::IAudioStream* getOutputStream(uint8_t i) override {
        if (i == 0) return s0;
        if (i == 1) return s1;
        return nullptr;
    }
    CapturingInt16Stream* s0 = nullptr;
    CapturingInt16Stream* s1 = nullptr;
};

constexpr uint32_t kFrames = 64;

class ConstGenerator : public crosspad::IAudioNode {
public:
    explicit ConstGenerator(float v) : value_(v) {}
    const char* name() const override { return "ConstGen"; }
    bool isGenerator() const override { return true; }
    void mix(float* out, uint32_t frames) override {
        for (uint32_t i = 0; i < frames * 2; ++i) out[i] += value_;
    }
private:
    float value_;
};

} // namespace

TEST_CASE("PcAudioModule: setup allocates per-stream buses", "[audio][pc-module]") {
    TestablePcAudioModule m;
    crosspad::AudioModuleConfig cfg;
    cfg.sampleRate = 48000;
    cfg.frameCount = kFrames;
    REQUIRE(m.setup(cfg));
    REQUIRE(m.getConfig().frameCount == kFrames);
}

TEST_CASE("PcAudioModule: default node-chain process pushes to both streams",
          "[audio][pc-module]") {
    TestablePcAudioModule m;
    CapturingInt16Stream s0, s1;
    m.s0 = &s0; m.s1 = &s1;

    crosspad::AudioModuleConfig cfg;
    cfg.frameCount = kFrames;
    REQUIRE(m.setup(cfg));

    ConstGenerator gen(0.25f);
    m.addNode(&gen);

    m.process();   // single tick, no thread

    REQUIRE(s0.pushes == 1);
    REQUIRE(s1.pushes == 1);
    const int16_t expected = static_cast<int16_t>(0.25f * 32767.0f);
    for (int16_t v : s0.captured) REQUIRE(std::abs(static_cast<int>(v - expected)) <= 1);
    for (int16_t v : s1.captured) REQUIRE(std::abs(static_cast<int>(v - expected)) <= 1);
}

TEST_CASE("PcAudioModule: closed stream is skipped", "[audio][pc-module]") {
    TestablePcAudioModule m;
    CapturingInt16Stream s0, s1;
    s1.open = false;
    m.s0 = &s0; m.s1 = &s1;

    crosspad::AudioModuleConfig cfg;
    cfg.frameCount = kFrames;
    REQUIRE(m.setup(cfg));
    ConstGenerator gen(0.5f);
    m.addNode(&gen);

    m.process();
    REQUIRE(s0.pushes == 1);
    REQUIRE(s1.pushes == 0);
}

TEST_CASE("PcAudioModule: mixer override path renders via mixer.render",
          "[audio][pc-module][mixer]") {
    TestablePcAudioModule m;
    CapturingInt16Stream s0, s1;
    m.s0 = &s0; m.s1 = &s1;

    AudioMixerEngine mixer;
    mixer.setup(kFrames, 48000, 2);

    ConstSynth synth(0.5f);
    crosspad::SynthEngineNode synthNode(&synth);
    mixer.addChannel(&synthNode, "SYNTH");
    mixer.setRouteEnabled(0, 0, true);   // SYNTH → OUT1 only
    clearTestAudioInputs();

    m.setMixerEngine(&mixer);

    crosspad::AudioModuleConfig cfg;
    cfg.frameCount = kFrames;
    REQUIRE(m.setup(cfg));

    m.process();

    // OUT1: synth at 0.5 → int16 ≈ 16383
    REQUIRE(s0.pushes == 1);
    REQUIRE(s1.pushes == 1);
    const int16_t expected0 = static_cast<int16_t>(0.5f * 32767.0f);
    for (int16_t v : s0.captured) REQUIRE(std::abs(static_cast<int>(v - expected0)) <= 1);
    // OUT2: silent — only SYNTH→OUT1 is enabled
    for (int16_t v : s1.captured) REQUIRE(v == 0);

    m.setMixerEngine(nullptr);
}

TEST_CASE("PcAudioModule: aux stream mirrors OUT1 in mixer mode",
          "[audio][pc-module][mixer][aux]") {
    TestablePcAudioModule m;
    CapturingInt16Stream s0, s1;
    m.s0 = &s0; m.s1 = &s1;

    CapturingInt16Stream aux;
    m.setAuxStream(&aux);

    AudioMixerEngine mixer;
    mixer.setup(kFrames, 48000, 2);

    ConstSynth synth(0.3f);
    crosspad::SynthEngineNode synthNode(&synth);
    mixer.addChannel(&synthNode, "SYNTH");
    mixer.setRouteEnabled(0, 0, true);   // SYNTH → OUT1 only

    m.setMixerEngine(&mixer);

    crosspad::AudioModuleConfig cfg;
    cfg.frameCount = kFrames;
    REQUIRE(m.setup(cfg));

    m.process();

    REQUIRE(aux.pushes == 1);
    REQUIRE(aux.captured.size() == kFrames * 2);
    REQUIRE(aux.captured == s0.captured);

    m.setMixerEngine(nullptr);
    m.setAuxStream(nullptr);
}

TEST_CASE("PcAudioModule: aux stream still receives OUT1 when physical stream is closed",
          "[audio][pc-module][mixer][aux]") {
    TestablePcAudioModule m;
    CapturingInt16Stream s0, s1;
    s0.open = false;   // no physical device open on OUT1
    m.s0 = &s0; m.s1 = &s1;

    CapturingInt16Stream aux;
    m.setAuxStream(&aux);

    AudioMixerEngine mixer;
    mixer.setup(kFrames, 48000, 2);

    ConstSynth synth(0.3f);
    crosspad::SynthEngineNode synthNode(&synth);
    mixer.addChannel(&synthNode, "SYNTH");
    mixer.setRouteEnabled(0, 0, true);   // SYNTH → OUT1 only

    m.setMixerEngine(&mixer);

    crosspad::AudioModuleConfig cfg;
    cfg.frameCount = kFrames;
    REQUIRE(m.setup(cfg));

    m.process();

    REQUIRE(s0.pushes == 0);   // physical stream closed, never pushed
    REQUIRE(aux.pushes == 1);  // aux still tapped
    const int16_t expected = static_cast<int16_t>(0.3f * 32767.0f);
    for (int16_t v : aux.captured) REQUIRE(std::abs(static_cast<int>(v - expected)) <= 1);

    m.setMixerEngine(nullptr);
    m.setAuxStream(nullptr);
}

TEST_CASE("PcAudioModule: peak meter tracks bus0 in mixer mode",
          "[audio][pc-module][mixer]") {
    TestablePcAudioModule m;
    CapturingInt16Stream s0, s1;
    m.s0 = &s0; m.s1 = &s1;

    AudioMixerEngine mixer;
    mixer.setup(kFrames, 48000, 2);

    ConstSynth synth(0.4f);
    crosspad::SynthEngineNode synthNode(&synth);
    mixer.addChannel(&synthNode, "SYNTH");
    mixer.setRouteEnabled(0, 0, true);

    m.setMixerEngine(&mixer);

    crosspad::AudioModuleConfig cfg;
    cfg.frameCount = kFrames;
    REQUIRE(m.setup(cfg));
    m.process();

    float l = 0, r = 0;
    m.getOutputLevel(0, l, r);
    REQUIRE_THAT(l, WithinAbs(0.4f, 1e-3f));
    REQUIRE_THAT(r, WithinAbs(0.4f, 1e-3f));

    m.setMixerEngine(nullptr);
}

TEST_CASE("PcAudioModule: paced audio thread sustains nominal production rate",
          "[audio][pc-module][pacing]") {
    // Regression for the crackle bug: relative sleep_for pacing loses the
    // kernel wakeup overshoot every cycle (~5% deficit at 128/48000 on a
    // desktop scheduler), starving the RtAudio ring. Absolute-deadline pacing
    // keeps long-run production exact; 3% tolerance absorbs CI jitter. By the
    // clock: a second's sleep takes longer on a shared machine (1.12 s on
    // GitHub's macOS).
    // Up to three seconds, one good one is enough: a machine that holds the
    // thread up for 13 ms as the second ends is late once, pacing that loses
    // time is late in all of them.
    for (int left = 2; ; --left) {
        TestablePcAudioModule m;
        CapturingInt16Stream s0, s1;
        m.s0 = &s0; m.s1 = &s1;

        crosspad::AudioModuleConfig cfg;
        cfg.sampleRate = 48000;
        cfg.frameCount = 128;
        REQUIRE(m.setup(cfg));

        const auto started = std::chrono::steady_clock::now();
        m.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        m.stop();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

        const double frames = static_cast<double>(s0.captured.size() / 2);
        const uint32_t cycles = m.diagCycles_.load();
        const uint64_t avgPeriodUs = cycles ? m.diagPeriodUsSum_.load() / cycles : 0;
        const bool good = frames >= 48000 * seconds * 0.97 && frames <= 48000 * seconds * 1.03 &&
                          cycles > 100 && avgPeriodUs <= 2694 && avgPeriodUs >= 2600;
        if (!good && left) continue;
        INFO("produced " << frames << " frames in " << seconds << " s (nominal 48000 a second)");
        REQUIRE(frames >= 48000 * seconds * 0.97);
        REQUIRE(frames <= 48000 * seconds * 1.03);

        // The wall-clock frame count above masks small drifts with start/stop
        // window latency — the sharp oracle is the measured average loop period.
        // Relative sleep_for pacing loses the wakeup overshoot every cycle
        // (measured +55us in the simulator => ~2% deficit => ring starvation =>
        // crackles); absolute-deadline pacing keeps the average at nominal.
        REQUIRE(cycles > 100);
        INFO("avg loop period " << avgPeriodUs << "us over " << cycles
             << " cycles (nominal 2667us)");
        REQUIRE(avgPeriodUs <= 2694);   // 1 %: half the fault, more than a shared CI machine is late
        REQUIRE(avgPeriodUs >= 2600);
        break;
    }
}
