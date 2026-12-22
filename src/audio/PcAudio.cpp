/**
 * @file PcAudio.cpp
 * @brief PC audio output implementation via RtAudio (WASAPI on Windows)
 */

#include "PcAudio.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <string>

#if defined(__linux__) && defined(USE_VIRTUAL_AUDIO)
#define CP_SINK_OUTPUT 1
#include <chrono>
#include <thread>
#include <pulse/error.h>
#include <pulse/simple.h>
#ifdef USE_PIPEWIRE
#include "InstanceEnv.hpp"
#include "pipewire/PwProducer.hpp"
#endif
#endif

int pcAudioRtPriority()
{
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
    return 0;
#else
    const char* asked = std::getenv("CROSSPAD_RT_AUDIO");
    if (!asked) return 0;
    const int prio = std::atoi(asked);
    return prio > 0 ? prio : kRtAudioDefaultPriority;
#endif
}

PcAudioOutput::PcAudioOutput() = default;

PcAudioOutput::~PcAudioOutput() {
    end();
}

void PcAudioOutput::startBridge() {
    crosspad::AsyncResampler::Config cfg;
    cfg.inRate   = sampleRate_;
    cfg.outRate  = deviceRate_;
    cfg.inBlock  = bufferFrames_;
    cfg.outBlock = deviceFrames_;
#ifdef __EMSCRIPTEN__
    cfg.locked = true;   // the page pulls the engine and the output together
#endif
    bridge_.configure(cfg);
    watch_.restart();
    served_ = false;
    diagFrames_.store(0);
    streamOpen_ = true;
    gate_.open();
}

bool PcAudioOutput::begin(const std::string& deviceName, uint32_t engineRate,
                           uint32_t bufferFrames) {
    end();
    sampleRate_   = engineRate;
    bufferFrames_ = bufferFrames;
    auto onError = [this](RtAudioErrorType type, const std::string& text) {
        // While running this is the device thread: count, do not print.
        if (running_.load()) diagDeviceErrors_.fetch_add(1, std::memory_order_relaxed);
        else if (type != RTAUDIO_WARNING) printf("[Audio] %s\n", text.c_str());
    };
    if (!device_.open(true, deviceName, engineRate, bufferFrames, &PcAudioOutput::rtAudioCallback, this, onError,
                      pcAudioRtPriority())) return false;
    deviceRate_   = device_.rate;
    deviceFrames_ = device_.frames;
    startBridge();
    if (!device_.start()) {
        gate_.close();
        streamOpen_ = false;
        return false;
    }
    running_ = true;
    currentDeviceName_ = device_.name;
    printf("[Audio] Stream started: %s, %u Hz (engine %u Hz), %u frames/buffer\n",
           currentDeviceName_.c_str(), deviceRate_, sampleRate_, deviceFrames_);
    return true;
}

#ifdef CP_SINK_OUTPUT
/// One beginOnSink() stream. The thread feeding it holds it too: a write to a
/// sink that never plays (an HDMI port with nothing on it) blocks for as long
/// as the sink stays silent, and end() must not wait for that.
struct PcSinkStream {
    pa_simple*        pa = nullptr;
    std::atomic<bool> run{true};
    std::atomic<bool> done{false};
};

bool PcAudioOutput::beginOnSink(const std::string& sinkName, uint32_t engineRate,
                                uint32_t bufferFrames) {
    end();
    // The stream is at the engine's rate; the server converts to the sink's.
    sampleRate_   = engineRate;
    deviceRate_   = engineRate;
    bufferFrames_ = bufferFrames;
    deviceFrames_ = std::max<uint32_t>(
        bufferFrames, static_cast<uint32_t>(uint64_t(bufferFrames) * engineRate / 48000));
    if (!openOnSink(sinkName)) return false;
    currentDeviceName_ = sinkName.empty() ? "System default" : sinkName;
    printf("[Audio] Stream started on %s, %u Hz, %u frames/buffer (%s)\n", currentDeviceName_.c_str(),
           sampleRate_, deviceFrames_, pw_ ? "PipeWire" : "PulseAudio");
    return true;
}

bool PcAudioOutput::openOnSink(const std::string& sinkName) {
#ifdef USE_PIPEWIRE
    {
        startBridge();
        pw_ = std::make_shared<crosspad_pc::PwProducer>();
        crosspad_pc::PwProducer::Config stream{crosspad_pc::instance::nodeName("crosspad_play"), "CrossPad"};
        stream.sink   = sinkName;
        stream.rate   = deviceRate_;
        stream.frames = deviceFrames_;
        if (pw_->start(stream, [this](int16_t* out, uint32_t frames) { handleCallback(out, frames, 0); })) return true;
        pw_.reset();
        gate_.close();
        streamOpen_ = false;
    }
#endif
    if (sinkName.empty()) return false;

    // Naming the sink here makes the server create the stream on it (its
    // target), instead of on the default and moved afterwards: no moment on
    // the default, and nothing to find among other programs' streams.
    const pa_sample_spec spec{PA_SAMPLE_S16LE, sampleRate_, 2};
    const uint32_t frameBytes = 2 * sizeof(int16_t);
    pa_buffer_attr attr;
    attr.maxlength = static_cast<uint32_t>(-1);
    attr.tlength   = deviceFrames_ * 4 * frameBytes;   // ~21 ms at 256/48k
    attr.prebuf    = static_cast<uint32_t>(-1);
    attr.minreq    = deviceFrames_ * frameBytes;
    attr.fragsize  = static_cast<uint32_t>(-1);
    int err = 0;
    pa_simple* pa = pa_simple_new(nullptr, "CrossPad", PA_STREAM_PLAYBACK, sinkName.c_str(),
                                  "Output", &spec, nullptr, &attr, &err);
    if (!pa) {
        printf("[Audio] Sink '%s' would not open: %s\n", sinkName.c_str(), pa_strerror(err));
        return false;
    }

    startBridge();
    sink_ = std::make_shared<PcSinkStream>();
    sink_->pa = pa;
    std::thread([this, st = sink_, frames = deviceFrames_, name = sinkName]() {
        std::vector<int16_t> block(static_cast<size_t>(frames) * 2);
        while (st->run.load()) {
            handleCallback(block.data(), frames, 0);
            int werr = 0;
            // Blocks until the server has room: this is the stream's clock.
            if (pa_simple_write(st->pa, block.data(), block.size() * sizeof(int16_t), &werr) < 0) {
                printf("[Audio] Sink '%s' write failed: %s\n", name.c_str(), pa_strerror(werr));
                break;
            }
        }
        pa_simple_free(st->pa);
        st->done.store(true);
    }).detach();
    return true;
}
#else
bool PcAudioOutput::beginOnSink(const std::string&, uint32_t, uint32_t) { return false; }
#endif

void PcAudioOutput::end() {
    if (!device_.rt && !streamOpen_) return;
    gate_.close();
#ifdef CP_SINK_OUTPUT
#ifdef USE_PIPEWIRE
    pw_.reset();
#endif
    if (sink_) {
        // The feeding thread stops after its write returns; a sink that
        // stopped playing may hold that write, so wait a while, then leave
        // the stream to the thread (which frees it and never touches this
        // output again once it sees run == false).
        sink_->run.store(false);
        for (int i = 0; i < 50 && !sink_->done.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!sink_->done.load())
            printf("[Audio] Sink '%s' is not playing; its stream is left to close on its own\n",
                   currentDeviceName_.c_str());
        sink_.reset();
        streamOpen_ = false;
    }
#endif
    device_.close();
    running_ = false;
    streamOpen_ = false;
    currentDeviceName_.clear();
    printf("[Audio] Shutdown complete.\n");
}

uint32_t PcAudioOutput::write(const int16_t* interleavedSamples, uint32_t frameCount) {
    RtGate::Pass pass(gate_);
    if (!pass) return 0;
    return bridge_.write(interleavedSamples, frameCount, audioNowNs());
}

bool PcAudioOutput::failed() {
    if (!streamOpen_) return false;
    return watch_.dead(static_cast<uint32_t>(diagFrames_.load(std::memory_order_relaxed) / deviceFrames_),
                       static_cast<double>(deviceRate_) / deviceFrames_);
}

uint32_t PcAudioOutput::getSampleRate() const {
    return sampleRate_;
}

uint32_t PcAudioOutput::getBufferSize() const {
    return bufferFrames_;
}

void PcAudioOutput::getOutputLevel(int16_t& left, int16_t& right) const {
    left = outPeakL_.load(std::memory_order_relaxed);
    right = outPeakR_.load(std::memory_order_relaxed);
}

bool PcAudioOutput::isOpen() const {
    return streamOpen_;
}

std::string PcAudioOutput::getCurrentDeviceName() const {
    return currentDeviceName_;
}

// ── RtAudio callback ───────────────────────────────────────────────────

int PcAudioOutput::rtAudioCallback(void* outputBuffer, void* /*inputBuffer*/,
                                    unsigned int nFrames, double /*streamTime*/,
                                    RtAudioStreamStatus status, void* userData) {
    auto* self = static_cast<PcAudioOutput*>(userData);
    return self->handleCallback(static_cast<int16_t*>(outputBuffer), nFrames, status);
}

int PcAudioOutput::handleCallback(int16_t* outputBuffer, unsigned int nFrames,
                                   RtAudioStreamStatus status) {
    diagFrames_.fetch_add(nFrames, std::memory_order_relaxed);
    if (status & RTAUDIO_OUTPUT_UNDERFLOW) {
        // ALSA/device-level xrun reported by RtAudio. Counter only — no
        // printf on the RT callback thread; the module thread reports.
        diagAlsaUnderflows_.fetch_add(1, std::memory_order_relaxed);
    }

    // Rendered here and now, or taken from the ring another clock fills.
    IRenderOnDemand* renderer = renderer_.load(std::memory_order_acquire);
    const bool pulled = renderer && renderer->renderFor(*this, nFrames);
    if ((pulled ? bridge_.readPulled(outputBuffer, nFrames) : bridge_.read(outputBuffer, nFrames, audioNowNs())) == nFrames)
        served_ = true;
    else if (served_)
        diagRingShortfalls_.fetch_add(1, std::memory_order_relaxed);

    // Compute peak levels
    int16_t maxL = 0, maxR = 0;
    for (unsigned int i = 0; i < nFrames; i++) {
        int16_t absL = outputBuffer[i * 2];
        int16_t absR = outputBuffer[i * 2 + 1];
        if (absL < 0) absL = (absL == INT16_MIN) ? INT16_MAX : -absL;
        if (absR < 0) absR = (absR == INT16_MIN) ? INT16_MAX : -absR;
        if (absL > maxL) maxL = absL;
        if (absR > maxR) maxR = absR;
    }
    outPeakL_.store(maxL, std::memory_order_relaxed);
    outPeakR_.store(maxR, std::memory_order_relaxed);

    return 0;
}
