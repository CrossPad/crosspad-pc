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
    /// input), resolved by the instance that opens it (RtAudio numbers
    /// devices per instance).
    /// The device runs at the rate it prefers; read() returns @p engineRate.
    bool begin(const std::string& deviceName, uint32_t engineRate,
               uint32_t bufferFrames = 256,
               RtAudio::Api api = RtAudio::UNSPECIFIED);

    /// Open the first input device whose name contains @p nameSubstring.
    /// On Linux forces the PulseAudio backend so that null-sink monitor
    /// sources (used by the virtual mixer sinks) are discoverable.
    /// Returns false if no match is found or the stream fails to start.
    bool beginByName(const std::string& nameSubstring, uint32_t engineRate,
                     uint32_t bufferFrames = 256);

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
    unsigned int getInputDeviceCount() const;
    std::string getInputDeviceName(unsigned int index) const;
    unsigned int getDefaultInputDevice() const;
    bool isOpen() const;

    /// Stop current stream and re-open on a different device.
    bool switchDevice(const std::string& deviceName);

    /// Name of the currently open input device (empty if closed).
    std::string getCurrentDeviceName() const;
    unsigned int getCurrentDeviceId() const;

private:
    std::unique_ptr<RtAudio> rtAudio_;
    crosspad::AsyncResampler bridge_;
    RtGate gate_;             ///< read() against end()/begin()
    StreamWatch watch_;
    std::atomic<uint32_t> callbacks_{0};

    uint32_t sampleRate_    = 48000;   ///< what read() returns
    uint32_t deviceRate_    = 48000;
    uint32_t bufferFrames_  = 256;
    std::atomic<bool> streamOpen_{false};
    unsigned int currentDeviceId_ = 0;
    std::string  currentDeviceName_;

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
