// The FM synth between the audio thread and whoever plays it.

#include <catch2/catch_test_macros.hpp>

#include "synth/MlPianoSynth.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

namespace {

constexpr uint32_t kFrames = 256;

float peakOfBlock(MlPianoSynth& synth)
{
    std::vector<float> out(kFrames * 2);
    synth.process(out.data(), kFrames);
    float p = 0.0f;
    for (float v : out) p = std::max(p, std::fabs(v));
    return p;
}

} // namespace

TEST_CASE("MlPianoSynth: a held note does not drop out while another thread plays", "[audio][synth]")
{
    MlPianoSynth synth;
    synth.setSampleRate(48000);
    synth.init();
    synth.noteOn(60, 127);
    for (int i = 0; i < 8; ++i) peakOfBlock(synth);   // past the attack
    REQUIRE(peakOfBlock(synth) > 0.001f);

    std::atomic<bool> stop{false};
    std::thread player([&] {
        while (!stop.load()) synth.setPitchBend(0);
    });
    int silent = 0;
    for (int i = 0; i < 100; ++i) {
        if (peakOfBlock(synth) == 0.0f) ++silent;
    }
    stop.store(true);
    player.join();

    CHECK(silent == 0);
}
