// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file PwProducer.hpp
 * @brief A PipeWire stream the graph takes sound from: an output played into
 *        a sink, or a source of its own that other programs record.
 *
 * The graph asks for each block on its real-time thread; whoever started the
 * stream fills it there. For PipeWire-gated translation units only.
 */

#ifdef __linux__

#include <pipewire/stream.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace crosspad_pc {

class PwProducer {
public:
    struct Config {
        std::string name;          ///< node.name
        std::string description;
        bool        source = false;   ///< a source for others; otherwise it plays
        std::string sink;          ///< plays: into this one and no other; "" follows the system's default
        uint32_t    rate = 48000;  ///< of what is filled in; the server converts
        uint32_t    frames = 256;  ///< the block asked of the graph
    };
    /// Fills interleaved stereo. The real-time thread: no allocation, no lock.
    using Fill = std::function<void(int16_t* out, uint32_t frames)>;

    PwProducer() = default;
    ~PwProducer() { stop(); }
    PwProducer(const PwProducer&) = delete;
    PwProducer& operator=(const PwProducer&) = delete;

    /// Blocks until the server took the stream (2 s at most). False without a
    /// server or when it refuses.
    bool start(const Config& cfg, Fill fill);
    /// @p fill is not called any more once it returns. Idempotent.
    void stop();

private:
    static void onProcess(void* self);
    static void onStateChanged(void* self, enum pw_stream_state old, enum pw_stream_state state, const char* error);
    void stopLocked();   ///< the PwContext's lock is held

    Fill fill_;
    std::string name_;
    struct pw_stream* stream_ = nullptr;
    struct spa_hook   listener_{};
    struct pw_stream_events events_{};
};

} // namespace crosspad_pc

#endif // __linux__
