#pragma once

/**
 * @file MlPianoSynth.hpp
 * @brief ISynthEngine wrapper around ML_SynthTools FmSynth
 *
 * Wraps the FmSynth_* global API into crosspad::ISynthEngine interface.
 * Audio thread calls process() to fill buffers; GUI/MIDI thread calls
 * noteOn/noteOff. Notes and parameters are queued and applied by process(),
 * so the FM synth is the audio thread's alone and a block is never left
 * unrendered because another thread was playing.
 */

#include <crosspad/synth/ISynthEngine.hpp>
#include <cstdint>
#include <atomic>
#include <mutex>
#include <vector>

class MlPianoSynth : public crosspad::ISynthEngine {
public:
    MlPianoSynth() = default;
    ~MlPianoSynth() override = default;

    void init() override;
    void cleanup() override;

    void noteOn(uint8_t note, uint8_t velocity) override;
    void noteOff(uint8_t note) override;

    void setPitchBend(int16_t bend) override;

    void setAttack(float value) override;
    void setDecay(float value) override;
    void setSustain(uint8_t value) override;
    uint8_t getSustain() override;
    void setRelease(float value) override;

    void setFilterCutoff(float value) override;
    void setFilterReso(float value) override;

    void setWaveform(uint8_t osc, uint8_t waveformIdx) override;
    void setOscVolume(uint8_t osc, float volume) override;
    void setOscPitch(uint8_t osc, float pitch) override;

    void setDelayEnabled(bool en) override;
    void setDelayTime(float value) override;
    void setDelayFeedback(float value) override;
    void setDelayMix(float value) override;

    void setReverbEnabled(bool en) override;
    void setReverbDecay(float value) override;
    void setReverbMix(float value) override;

    void getLevel(int16_t& left, int16_t& right) override;

    /// Set the FM synth MIDI channel (0-15) — selects from built-in presets
    void setMidiChannel(uint8_t ch);
    uint8_t getMidiChannel() const { return midiChannel_; }

    /**
     * @brief Process audio: generate stereo int16 interleaved samples (legacy path)
     * @param stereoOut  Output buffer (interleaved L,R,L,R,...)
     * @param frames     Number of stereo frames to generate
     */
    void process(int16_t* stereoOut, uint32_t frames);

    /**
     * @brief Process audio: generate stereo float interleaved samples [-1.0, 1.0].
     *
     * Preferred path — keeps DSP in float end-to-end. Override of
     * crosspad::ISynthEngine::process(float*, frames).
     */
    void process(float* stereoOut, uint32_t frames) override;

    uint32_t getSampleRate() const { return sampleRate_; }
    void setSampleRate(uint32_t sr) { sampleRate_ = sr; }
    void setFeedback(float value);

private:
    enum class Op : uint8_t { NoteOn, NoteOff, Bend, Attack, Decay, Sustain, Release, Feedback };
    struct Cmd {
        Op op;
        uint8_t channel;
        uint8_t note;
        float value;
    };
    static constexpr size_t kQueueSize = 512;

    void push(const Cmd& cmd);
    void apply(const Cmd& cmd);
    /// Applies what was queued and renders into monoBuf_.
    void render(uint32_t frames);

    uint32_t sampleRate_ = 44100;
    uint8_t midiChannel_ = 0;
    bool initialized_ = false;
    std::mutex queueMutex_;       ///< guards queue_ only
    std::vector<Cmd> queue_;      ///< from the players
    std::vector<Cmd> batch_;      ///< the audio thread's, being applied
    std::vector<float> monoBuf_;  ///< Pre-allocated temp buffer for FmSynth_Process
    std::atomic<int16_t> peakL_{0};
    std::atomic<int16_t> peakR_{0};
};
