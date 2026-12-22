/**
 * @file PcAudioInput.cpp
 * @brief PC audio input implementation via RtAudio (WASAPI on Windows)
 */

#include "PcAudioInput.hpp"
#include <cstdio>
#include <cstring>

PcAudioInput::PcAudioInput() = default;

PcAudioInput::~PcAudioInput() {
    end();
}

bool PcAudioInput::begin(const std::string& deviceName, uint32_t engineRate, uint32_t bufferFrames) {
    end();
    if (!device_.open(false, deviceName, engineRate, bufferFrames, &PcAudioInput::rtAudioCallback, this))
        return false;
    sampleRate_ = engineRate;
    crosspad::AsyncResampler::Config cfg;
    cfg.inRate  = device_.rate;
    cfg.outRate = engineRate;
    cfg.inBlock = cfg.outBlock = device_.frames;
#ifdef __EMSCRIPTEN__
    cfg.locked = true;
#endif
    bridge_.configure(cfg);
    watch_.restart();
    callbacks_.store(0);
    streamOpen_ = true;
    gate_.open();
    if (!device_.start()) {
        gate_.close();
        streamOpen_ = false;
        return false;
    }
    printf("[AudioIn] Stream started: %s, %u Hz (engine %u Hz), %u frames/buffer\n",
           device_.name.c_str(), device_.rate, sampleRate_, device_.frames);
    return true;
}

void PcAudioInput::end() {
    if (!device_.rt && !streamOpen_) return;
    gate_.close();
    device_.close();
    streamOpen_ = false;
    printf("[AudioIn] Shutdown complete.\n");
}

uint32_t PcAudioInput::read(int16_t* interleavedSamples, uint32_t frameCount) {
    RtGate::Pass pass(gate_);
    if (!pass) return 0;
    return bridge_.read(interleavedSamples, frameCount, audioNowNs());
}

bool PcAudioInput::failed() {
    if (!streamOpen_) return false;
    return watch_.dead(callbacks_.load(std::memory_order_relaxed),
                       static_cast<double>(device_.rate) / device_.frames);
}

uint32_t PcAudioInput::getSampleRate() const {
    return sampleRate_;
}

uint32_t PcAudioInput::getBufferSize() const {
    return device_.frames;
}

void PcAudioInput::getInputLevel(int16_t& left, int16_t& right) const {
    left = inPeakL_.load(std::memory_order_relaxed);
    right = inPeakR_.load(std::memory_order_relaxed);
}

bool PcAudioInput::isOpen() const {
    return streamOpen_;
}

std::string PcAudioInput::getCurrentDeviceName() const {
    return device_.name;
}

// -- RtAudio callback --

int PcAudioInput::rtAudioCallback(void* /*outputBuffer*/, void* inputBuffer,
                                   unsigned int nFrames, double /*streamTime*/,
                                   RtAudioStreamStatus status, void* userData) {
    auto* self = static_cast<PcAudioInput*>(userData);
    return self->handleCallback(static_cast<const int16_t*>(inputBuffer), nFrames, status);
}

int PcAudioInput::handleCallback(const int16_t* inputBuffer, unsigned int nFrames,
                                  RtAudioStreamStatus status) {
    callbacks_.fetch_add(1, std::memory_order_relaxed);
    if (status & RTAUDIO_INPUT_OVERFLOW) diagOverflows_.fetch_add(1, std::memory_order_relaxed);

    if (!inputBuffer) return 0;

    bridge_.write(inputBuffer, nFrames, audioNowNs());

    // Compute peak levels
    int16_t maxL = 0, maxR = 0;
    for (unsigned int i = 0; i < nFrames; i++) {
        int16_t absL = inputBuffer[i * 2];
        int16_t absR = inputBuffer[i * 2 + 1];
        if (absL < 0) absL = (absL == INT16_MIN) ? INT16_MAX : -absL;
        if (absR < 0) absR = (absR == INT16_MIN) ? INT16_MAX : -absR;
        if (absL > maxL) maxL = absL;
        if (absR > maxR) maxR = absR;
    }
    inPeakL_.store(maxL, std::memory_order_relaxed);
    inPeakR_.store(maxR, std::memory_order_relaxed);

    return 0;
}
