/**
 * @file MlPianoSynth.cpp
 * @brief ISynthEngine implementation wrapping ML_SynthTools FmSynth
 */

#include "MlPianoSynth.hpp"
#include <ml_fm.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <vector>

void MlPianoSynth::init()
{
    if (initialized_) return;

    printf("[MlPianoSynth] Initializing FM synth (sr=%u, ch=%u)\n", sampleRate_, midiChannel_);
    FmSynth_Init(static_cast<float>(sampleRate_));

    // AudioEngineSettings allows frameCount up to 512; PcAudioModule floors at 128.
    // Pre-size for 2048 so process() never allocates on the audio thread even if
    // limits grow.
    monoBuf_.assign(2048, 0.0f);
    queue_.reserve(kQueueSize);
    batch_.reserve(kQueueSize);

    initialized_ = true;
}

void MlPianoSynth::cleanup()
{
    initialized_ = false;
}

void MlPianoSynth::push(const Cmd& cmd)
{
    if (!initialized_) return;
    std::lock_guard<std::mutex> lock(queueMutex_);
    // Full only if nothing renders; the newest matter (a later note-off).
    if (queue_.size() >= kQueueSize) queue_.erase(queue_.begin());
    queue_.push_back(cmd);
}

void MlPianoSynth::apply(const Cmd& cmd)
{
    switch (cmd.op) {
    case Op::NoteOn:   FmSynth_NoteOn(cmd.channel, cmd.note, cmd.value); break;
    case Op::NoteOff:  FmSynth_NoteOff(cmd.channel, cmd.note); break;
    case Op::Bend:     FmSynth_PitchBend(cmd.channel, cmd.value); break;
    case Op::Attack:   FmSynth_Attack(0, cmd.value); break;
    case Op::Decay:    FmSynth_Decay1(0, cmd.value); break;
    case Op::Sustain:  FmSynth_DecayL(0, cmd.value); break;
    case Op::Release:  FmSynth_Release(0, cmd.value); break;
    case Op::Feedback: FmSynth_Feedback(0, cmd.value); break;
    }
}

void MlPianoSynth::render(uint32_t frames)
{
    // try_lock: a player holding the queue only delays its note by a block.
    if (queueMutex_.try_lock()) {
        batch_.swap(queue_);
        queueMutex_.unlock();
    }
    for (const Cmd& cmd : batch_) apply(cmd);
    batch_.clear();
    FmSynth_Process(nullptr, monoBuf_.data(), static_cast<int>(frames));
}

void MlPianoSynth::noteOn(uint8_t note, uint8_t velocity)
{
    push({Op::NoteOn, midiChannel_, note, velocity / 127.0f});
}

void MlPianoSynth::noteOff(uint8_t note)
{
    push({Op::NoteOff, midiChannel_, note, 0.0f});
}

void MlPianoSynth::setPitchBend(int16_t bend)
{
    push({Op::Bend, midiChannel_, 0, bend / 8192.0f});
}

void MlPianoSynth::setAttack(float value)
{
    push({Op::Attack, 0, 0, value});
}

void MlPianoSynth::setDecay(float value)
{
    push({Op::Decay, 0, 0, value});
}

void MlPianoSynth::setSustain(uint8_t value)
{
    push({Op::Sustain, 0, 0, value / 127.0f});
}

uint8_t MlPianoSynth::getSustain()
{
    return 64; // stub
}

void MlPianoSynth::setRelease(float value)
{
    push({Op::Release, 0, 0, value});
}

void MlPianoSynth::setFeedback(float value)
{
    push({Op::Feedback, 0, 0, value});
}

void MlPianoSynth::setFilterCutoff(float) {}
void MlPianoSynth::setFilterReso(float) {}

void MlPianoSynth::setWaveform(uint8_t, uint8_t) {}
void MlPianoSynth::setOscVolume(uint8_t, float) {}
void MlPianoSynth::setOscPitch(uint8_t, float) {}

void MlPianoSynth::setDelayEnabled(bool) {}
void MlPianoSynth::setDelayTime(float) {}
void MlPianoSynth::setDelayFeedback(float) {}
void MlPianoSynth::setDelayMix(float) {}

void MlPianoSynth::setReverbEnabled(bool) {}
void MlPianoSynth::setReverbDecay(float) {}
void MlPianoSynth::setReverbMix(float) {}

void MlPianoSynth::getLevel(int16_t& left, int16_t& right)
{
    left = peakL_.load(std::memory_order_relaxed);
    right = peakR_.load(std::memory_order_relaxed);
}

void MlPianoSynth::setMidiChannel(uint8_t ch)
{
    if (ch < 16) {
        midiChannel_ = ch;
        printf("[MlPianoSynth] Channel set to %u\n", ch);
    }
}

void MlPianoSynth::process(int16_t* stereoOut, uint32_t frames)
{
    if (!initialized_ || frames == 0) {
        std::memset(stereoOut, 0, frames * 2 * sizeof(int16_t));
        return;
    }

    // Guard against audio-thread allocation: monoBuf_ is pre-sized in init().
    // If a larger request ever arrives, emit silence instead of resizing here.
    if (monoBuf_.size() < frames) {
        std::memset(stereoOut, 0, frames * 2 * sizeof(*stereoOut));
        return;
    }

    render(frames);

    // Convert float mono -> int16 stereo + track peak
    int16_t maxAbs = 0;
    for (uint32_t i = 0; i < frames; i++) {
        float sample = monoBuf_[i];
        // Soft clamp
        if (sample > 1.0f) sample = 1.0f;
        if (sample < -1.0f) sample = -1.0f;

        auto s = static_cast<int16_t>(sample * 16384.0f);
        stereoOut[i * 2]     = s;
        stereoOut[i * 2 + 1] = s;

        int16_t abs_s = (s < 0) ? (int16_t)(s == INT16_MIN ? INT16_MAX : -s) : s;
        if (abs_s > maxAbs) maxAbs = abs_s;
    }

    peakL_.store(maxAbs, std::memory_order_relaxed);
    peakR_.store(maxAbs, std::memory_order_relaxed);
}

void MlPianoSynth::process(float* stereoOut, uint32_t frames)
{
    if (!initialized_ || frames == 0) {
        std::memset(stereoOut, 0, frames * 2 * sizeof(float));
        return;
    }

    // Guard against audio-thread allocation: monoBuf_ is pre-sized in init().
    // If a larger request ever arrives, emit silence instead of resizing here.
    if (monoBuf_.size() < frames) {
        std::memset(stereoOut, 0, frames * 2 * sizeof(*stereoOut));
        return;
    }

    render(frames);

    // Mono → interleaved stereo float, with FmSynth-style 0.5 gain attenuation
    // (matches the int16 path's *0.5 implicit in << 14 shift).
    constexpr float kSynthGain = 0.5f;
    float maxAbs = 0.0f;
    for (uint32_t i = 0; i < frames; ++i) {
        float s = monoBuf_[i] * kSynthGain;
        if (s >  1.0f) s =  1.0f;
        if (s < -1.0f) s = -1.0f;
        stereoOut[i * 2 + 0] = s;
        stereoOut[i * 2 + 1] = s;

        float abs_s = s < 0 ? -s : s;
        if (abs_s > maxAbs) maxAbs = abs_s;
    }

    auto peak = static_cast<int16_t>(maxAbs * 32767.0f);
    peakL_.store(peak, std::memory_order_relaxed);
    peakR_.store(peak, std::memory_order_relaxed);
}
