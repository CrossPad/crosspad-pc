// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef __linux__
#include "PwVirtualSource.hpp"

#include <cstdio>

namespace crosspad_pc {

bool PwVirtualSource::start(const char* nodeName, const char* description, uint32_t sampleRate, uint32_t bufferFrames)
{
    sampleRate_ = sampleRate;
    crosspad::AsyncResampler::Config cfg;
    cfg.inRate = cfg.outRate = sampleRate;   // the server converts to the graph's
    cfg.inBlock = cfg.outBlock = bufferFrames;
    bridge_.configure(cfg);
    PwProducer::Config stream{nodeName, description};
    stream.source = true;
    stream.rate   = sampleRate;
    stream.frames = bufferFrames;
    if (!stream_.start(stream, [this](int16_t* out, uint32_t n) { bridge_.read(out, n, audioNowNs()); })) return false;
    gate_.open();
    open_.store(true, std::memory_order_release);
    printf("[PwSource] '%s' up (%s, S16/%u/2ch)\n", nodeName, description, sampleRate);
    return true;
}

void PwVirtualSource::stop()
{
    gate_.close();
    open_.store(false, std::memory_order_release);
    stream_.stop();
}

uint32_t PwVirtualSource::supportedFormats() const {
    return crosspad::audioFormatMask(crosspad::AudioFormat::Int16);
}

uint32_t PwVirtualSource::pushSamples(const void* samples, crosspad::AudioFormat fmt, uint32_t frames)
{
    RtGate::Pass pass(gate_);
    if (!pass || fmt != crosspad::AudioFormat::Int16) return 0;
    return bridge_.write(static_cast<const int16_t*>(samples), frames, audioNowNs());
}

} // namespace crosspad_pc

#endif // __linux__
