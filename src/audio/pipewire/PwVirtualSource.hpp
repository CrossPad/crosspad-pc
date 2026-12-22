// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file PwVirtualSource.hpp
 * @brief CrossPad's OUT1 mix as a microphone ("CrossPad Out") that OBS or a
 *        DAW records directly. For PipeWire-gated translation units only.
 */

#ifdef __linux__

#include <crosspad/audio/AsyncResampler.hpp>
#include <crosspad/audio/IAudioModule.hpp>

#include "../RtGate.hpp"
#include "PwProducer.hpp"

#include <cstdint>

namespace crosspad_pc {

class PwVirtualSource : public crosspad::IAudioStream {
public:
    /// Create the source @p nodeName. False without a sound server.
    bool start(const char* nodeName, const char* description, uint32_t sampleRate, uint32_t bufferFrames = 256);
    void stop();

    // crosspad::IAudioStream
    uint32_t supportedFormats() const override;
    uint32_t pushSamples(const void* samples, crosspad::AudioFormat fmt, uint32_t frames) override;
    bool isOpen() const override { return open_.load(std::memory_order_acquire); }
    uint32_t getSampleRate() const override { return sampleRate_; }

private:
    PwProducer stream_;
    crosspad::AsyncResampler bridge_;   ///< engine clock -> graph clock
    RtGate gate_;
    std::atomic<bool> open_{false};
    uint32_t sampleRate_ = 48000;
};

} // namespace crosspad_pc

#endif // __linux__
