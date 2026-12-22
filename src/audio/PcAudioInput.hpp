#pragma once

/**
 * @file PcAudioInput.hpp
 * @brief PC audio input via RtAudio (WASAPI on Windows)
 *
 * Implements crosspad::IAudioInput for the desktop simulator.
 * Mirrors PcAudioOutput pattern but captures audio instead of playing it.
 */

#include <crosspad/synth/IAudioInput.hpp>
#include <RtAudio.h>
#include <crosspad/audio/AsyncResampler.hpp>

#include "RtDevice.hpp"
#include "RtGate.hpp"

#include <atomic>
#include <memory>
#include <string>

class PcAudioInput : public crosspad::IAudioInput {
public:
    PcAudioInput();
    ~PcAudioInput();

    PcAudioInput(const PcAudioInput&) = delete;
    PcAudioInput& operator=(const PcAudioInput&) = delete;

    // -- Lifecycle --
    /// Open the input device RtAudio calls @p deviceName ("" = its default
    /// input).
    /// The device runs at the rate it prefers; read() returns @p engineRate.
    bool begin(const std::string& deviceName, uint32_t engineRate, uint32_t bufferFrames = 256);
    void end();

    // -- IAudioInput --
    uint32_t read(int16_t* interleavedSamples, uint32_t frameCount) override;
    uint32_t getSampleRate() const override;
    uint32_t getBufferSize() const override;
    void getInputLevel(int16_t& left, int16_t& right) const override;

    crosspad::AsyncResampler::Stats getBridgeStats() const { return bridge_.stats(); }
    /// True when the open stream stopped being served. Poll from one thread.
    bool failed();

    // -- Device management --
    bool isOpen() const;

    /// Name of the currently open input device (empty if closed).
    std::string getCurrentDeviceName() const;

private:
    RtDevice device_;
    crosspad::AsyncResampler bridge_;
    RtGate gate_;             ///< read() against end()/begin()
    StreamWatch watch_;
    std::atomic<uint32_t> callbacks_{0};

    uint32_t sampleRate_    = 48000;   ///< what read() returns
    std::atomic<bool> streamOpen_{false};

    std::atomic<int16_t> inPeakL_{0};
    std::atomic<int16_t> inPeakR_{0};

    static int rtAudioCallback(void* outputBuffer, void* inputBuffer,
                                unsigned int nFrames, double streamTime,
                                RtAudioStreamStatus status, void* userData);
    int handleCallback(const int16_t* inputBuffer, unsigned int nFrames,
                       RtAudioStreamStatus status);

public:
    std::atomic<uint32_t> diagOverflows_{0};
};
