// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file PcAudioModule.hpp
 * @brief PC IAudioModule built on AbstractAudioModule.
 *
 * Wraps the output devices (PcAudioOutput) as IAudioStream instances. The
 * first one that is playing has the pipeline render each time it asks for
 * sound, on its own thread: nothing waits in a ring on the way to it. With no
 * device playing a thread renders at the clock's pace. DSP is done in
 * float by the node chain inherited from AbstractAudioModule; conversion
 * to the stream's native format happens only at push boundary.
 *
 * Optional AudioMixerEngine override: when set, process() bypasses the
 * default node chain and hands rendering to mixer.render(out0, out1, frames),
 * giving the mixer its full per-stream routing matrix in a single-writer
 * topology. AbstractAudioModule.bus_ is unused in that mode; per-stream
 * float buffers live here as mixerBus_.
 */

#include <chrono>
#include <crosspad/audio/AbstractAudioModule.hpp>
#include <atomic>
#include <thread>
#include <memory>
#include <mutex>
#include <vector>

#include "PcAudio.hpp"

class PcAudioInput;
class AudioMixerEngine;

namespace crosspad_pc {

/**
 * @brief IAudioStream wrapping a PcAudioOutput device.
 *
 * PcAudioOutput::write takes int16 interleaved, so this stream reports
 * Int16 as the only supported format. AbstractAudioModule converts from
 * the float bus at the push boundary.
 */
class PcRtAudioOutputStream : public crosspad::IAudioStream {
public:
    explicit PcRtAudioOutputStream(PcAudioOutput* device = nullptr) : device_(device) {}

    void setDevice(PcAudioOutput* device) { device_ = device; }
    PcAudioOutput* getDevice() const { return device_; }

    uint32_t supportedFormats() const override;
    uint32_t pushSamples(const void* samples, crosspad::AudioFormat fmt, uint32_t frames) override;
    bool isOpen() const override;
    uint32_t getSampleRate() const override;

private:
    PcAudioOutput* device_ = nullptr;
};

/**
 * @brief PC audio processing pipeline.
 *
 * Inherits the float bus + node chain default pipeline from
 * AbstractAudioModule. Owns two output streams (OUT1/OUT2).
 */
class PcAudioModule : public crosspad::AbstractAudioModule, public IRenderOnDemand {
public:
    static constexpr uint8_t NUM_OUTPUTS = 2;
    /// A third mixer bus nothing plays: the pads alone, what a song bounce
    /// records (the board's "USB rec" bus).
    static constexpr uint8_t CAPTURE_BUS = NUM_OUTPUTS;
    static constexpr uint8_t NUM_BUSES = NUM_OUTPUTS + 1;
    /// Called on the audio thread with the capture bus after every render.
    using CaptureTap = void (*)(const float* bus, uint32_t frames);

    PcAudioModule() = default;
    ~PcAudioModule() override;

    bool setup(const crosspad::AudioModuleConfig& config) override;
    void teardown() override;
    void process() override;

    crosspad::IAudioStream* getOutputStream(uint8_t index) override;

    // ── PC-specific ───────────────────────────────────────────────

    /// Set output device (call before or after setup)
    void setOutputDevice(uint8_t index, PcAudioOutput* device);

    /// Install the mixer engine. When set, process() routes through
    /// mixer.render(out0, out1, frames) instead of the default node chain.
    /// Pass nullptr to fall back to the node chain.
    void setMixerEngine(AudioMixerEngine* mixer) { mixer_ = mixer; }

    /// With the mixer rendering, a node an app adds (DOOM's sound) is no mixer
    /// channel: it goes into a fixed table the render reads without a lock,
    /// and plays on OUT1. Without the mixer, the node chain. An app may add
    /// one while the render runs; one it removes must outlive the render pass
    /// that may still be in it.
    void addNode(crosspad::IAudioNode* node) override;
    void removeNode(crosspad::IAudioNode* node) override;

    /// Optional post-master tap of OUT1: every processMixer cycle the int16
    /// conversion of bus 0 is also pushed here (e.g. a PipeWire virtual
    /// source mirroring CrossPad's output as a "microphone"). Pass nullptr
    /// to detach. Plain interface pointer — no PipeWire/backend headers
    /// leak into this module; wiring happens at the app-init call site.
    void setAuxStream(crosspad::IAudioStream* aux) { aux_.store(aux, std::memory_order_release); }

    void setCaptureTap(CaptureTap tap) { captureTap_.store(tap, std::memory_order_release); }

    /// Start the audio processing thread
    void start();

    /// Stop the audio processing thread
    void stop();

    bool isRunning() const { return running_.load(); }

    bool renderFor(PcAudioOutput& out, uint32_t frames) override;

    /// Blocks the open outputs did not get in time so far. What was heard: a
    /// late pass alone their rings cover.
    unsigned missedBlocks() const;

private:
    PcRtAudioOutputStream outputs_[NUM_OUTPUTS];
    AudioMixerEngine* mixer_ = nullptr;
    static constexpr size_t kAppNodes = 4;
    std::atomic<crosspad::IAudioNode*> appNodes_[kAppNodes] = {};
    std::atomic<crosspad::IAudioStream*> aux_{nullptr};
    std::atomic<CaptureTap> captureTap_{nullptr};

    std::atomic<bool> running_{false};
    std::unique_ptr<std::thread> thread_;

public:
    // Diagnostic counters: written by who renders, read from the GUI diag
    // reporter. The period is the paced loop's alone.
    std::atomic<uint32_t> diagCycles_{0};
    std::atomic<uint64_t> diagPeriodUsSum_{0};   // sum of loop periods (us)
    std::atomic<uint32_t> diagPeriodUsMax_{0};
    std::atomic<uint64_t> diagProcessUsSum_{0};  // sum of process() durations (us)
    std::atomic<uint32_t> diagProcessUsMax_{0};

private:
    // Per-stream float buses for mixer-driven mode (sized in setup).
    std::vector<float>   mixerBus_[NUM_BUSES];
    std::vector<int16_t> pushScratchInt16_[NUM_OUTPUTS];

    // Ring overflow tracking and rate-limited logging
    uint32_t overflowCount_ = 0;
    uint32_t overflowReported_ = 0;
    uint64_t overflowFrames_ = 0;
    std::chrono::steady_clock::time_point overflowLastLog_{};
    static constexpr std::chrono::seconds overflowLogPeriod{10};

    /// An output that asked for nothing for this long renders no more.
    static constexpr int64_t kSilentNs = 200000000;
    std::atomic<int64_t> askedAt_[NUM_OUTPUTS] = {};
    std::mutex render_;   ///< held by who renders; two only meet when they change over
    std::atomic<uint32_t> late_{0};

    /// The output that has the pipeline render, NUM_OUTPUTS for none.
    uint8_t driver(int64_t now) const;
    void timedProcess();
    void audioThreadFunc();
    void processMixer();
};

} // namespace crosspad_pc
