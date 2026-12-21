#pragma once

/**
 * @file PcAudio.hpp
 * @brief PC audio output via RtAudio (WASAPI on Windows)
 *
 * Implements crosspad::IAudioOutput for the desktop simulator.
 * Pattern mirrors src/midi/PcMidi.hpp (RtMidi).
 */

#include <crosspad/synth/IAudioOutput.hpp>
#include <RtAudio.h>
#include <crosspad/audio/AsyncResampler.hpp>

#include "RtGate.hpp"

#include <atomic>
#include <memory>
#include <string>

struct PcSinkStream;

/// The real-time priority asked for with CROSSPAD_RT_AUDIO=<prio> (Linux, macOS),
/// 0 when the variable is not set. A value that is not a positive number means
/// kRtAudioDefaultPriority. The device callback runs at it, the render thread one
/// below; the system refuses both without the rights (rtprio in limits.conf).
int pcAudioRtPriority();
constexpr int kRtAudioDefaultPriority = 80;

class PcAudioOutput : public crosspad::IAudioOutput {
public:
    PcAudioOutput();
    ~PcAudioOutput();

    PcAudioOutput(const PcAudioOutput&) = delete;
    PcAudioOutput& operator=(const PcAudioOutput&) = delete;

    // ── Lifecycle ──────────────────────────────────────────────
    /// Open the output device RtAudio calls @p deviceName ("" = its default
    /// output). The name is resolved by the RtAudio instance that opens it:
    /// RtAudio numbers devices per instance, so an id from another
    /// enumeration can name a different device, or one with no outputs.
    /// write() takes frames at @p engineRate; the device runs at the rate it
    /// prefers, and the ring between them converts and takes up the drift.
    bool begin(const std::string& deviceName, uint32_t engineRate,
               uint32_t bufferFrames = 256);

    /// Open a stream created on the sound-server sink @p sinkName (Linux,
    /// PulseAudio or PipeWire). Born on that sink, it never follows the
    /// system default. False where there is no sound server, or the sink
    /// is not there.
    bool beginOnSink(const std::string& sinkName, uint32_t engineRate,
                     uint32_t bufferFrames = 256);
    void end();

    // ── IAudioOutput ───────────────────────────────────────────
    uint32_t write(const int16_t* interleavedSamples, uint32_t frameCount) override;
    uint32_t getSampleRate() const override;   ///< what write() takes
    uint32_t getBufferSize() const override;

    uint32_t getDeviceRate() const { return deviceRate_; }
    /// From write() to the sound server or driver taking the frame, ms; the
    /// device's own buffering comes on top.
    float getBridgeLatencyMs() const { return bridge_.latencyMs(); }
    crosspad::AsyncResampler::Stats getBridgeStats() const { return bridge_.stats(); }

    /// True when the open stream stopped being served (device unplugged, sink
    /// gone). Poll from one thread, a couple of seconds apart.
    bool failed();

    // ── Level metering ─────────────────────────────────────────
    void getOutputLevel(int16_t& left, int16_t& right) const;

    // ── Device management ──────────────────────────────────────
    unsigned int getOutputDeviceCount() const;
    std::string getOutputDeviceName(unsigned int index) const;
    unsigned int getDefaultOutputDevice() const;
    bool isOpen() const;

    /// Name of the currently open output device (empty if closed).
    std::string getCurrentDeviceName() const;
    unsigned int getCurrentDeviceId() const;

private:
    std::unique_ptr<RtAudio> rtAudio_;
    crosspad::AsyncResampler bridge_;
    RtGate gate_;          ///< write() against end()/begin()
    StreamWatch watch_;

    uint32_t sampleRate_ = 48000;   ///< the engine's
    uint32_t deviceRate_ = 48000;
    uint32_t bufferFrames_ = 256;   ///< as asked for
    uint32_t deviceFrames_ = 256;   ///< as the device opened
    std::atomic<bool> streamOpen_{false};
    std::atomic<bool> running_{false};   ///< past startStream()

    void startBridge();
    bool served_ = false;   ///< a full block has gone out: priming is not a shortfall
    unsigned int currentDeviceId_ = 0;
    std::string  currentDeviceName_;

    std::atomic<int16_t> outPeakL_{0};
    std::atomic<int16_t> outPeakR_{0};

    // beginOnSink(): the sound-server stream, shared with the thread feeding it.
    std::shared_ptr<PcSinkStream> sink_;

public:
    // Diagnostic counters (readable from any thread; written on the RtAudio
    // callback thread — counters only, logging happens on non-RT threads).
    std::atomic<uint32_t> diagRingShortfalls_{0};  // callback found < nFrames in ring
    std::atomic<uint32_t> diagAlsaUnderflows_{0};  // RTAUDIO_OUTPUT_UNDERFLOW status
    std::atomic<uint32_t> diagCallbacks_{0};
    std::atomic<uint32_t> diagDeviceErrors_{0};    // reported by RtAudio while running

private:

    static int rtAudioCallback(void* outputBuffer, void* inputBuffer,
                                unsigned int nFrames, double streamTime,
                                RtAudioStreamStatus status, void* userData);
    int handleCallback(int16_t* outputBuffer, unsigned int nFrames,
                       RtAudioStreamStatus status);
};
