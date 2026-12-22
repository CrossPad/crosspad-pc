// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef __linux__
#include "PwProducer.hpp"
#include "PwContext.hpp"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include <algorithm>
#include <cstdio>

namespace crosspad_pc {

void PwProducer::onProcess(void* userdata)
{
    auto* self = static_cast<PwProducer*>(userdata);
    struct pw_buffer* b = pw_stream_dequeue_buffer(self->stream_);
    if (!b) return;
    struct spa_data& d = b->buffer->datas[0];
    const uint32_t stride = 2 * sizeof(int16_t);
    uint32_t want = d.maxsize / stride;
    if (b->requested) want = std::min<uint32_t>(want, static_cast<uint32_t>(b->requested));
    self->fill_(static_cast<int16_t*>(d.data), want);
    d.chunk->offset = 0;
    d.chunk->stride = stride;
    d.chunk->size   = want * stride;
    pw_stream_queue_buffer(self->stream_, b);
}

void PwProducer::onStateChanged(void* userdata, enum pw_stream_state /*old*/, enum pw_stream_state state,
                                const char* error)
{
    auto* self = static_cast<PwProducer*>(userdata);
    if (error) printf("[PipeWire] stream '%s': %s\n", self->name_.c_str(), error);
    if (state == PW_STREAM_STATE_PAUSED || state == PW_STREAM_STATE_STREAMING || state == PW_STREAM_STATE_ERROR)
        pw_thread_loop_signal(PwContext::instance().loop(), false);
}

bool PwProducer::start(const Config& cfg, Fill fill)
{
    stop();
    auto& ctx = PwContext::instance();
    if (!ctx.init()) return false;
    name_ = cfg.name;
    fill_ = std::move(fill);

    char latency[32];
    snprintf(latency, sizeof latency, "%u/%u", cfg.frames, cfg.rate);

    PwContext::Lock lock(ctx);
    struct pw_properties* props = pw_properties_new(
        PW_KEY_NODE_NAME,        cfg.name.c_str(),
        PW_KEY_NODE_DESCRIPTION, cfg.description.c_str(),
        PW_KEY_NODE_NICK,        cfg.description.c_str(),
        PW_KEY_NODE_LATENCY,     latency,
        PW_KEY_AUDIO_CHANNELS,   "2",
        SPA_KEY_AUDIO_POSITION,  "FL,FR",
        nullptr);
    int flags = PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS;
    if (cfg.source) {
        // A plain source: as ".../Virtual" its ports come out as inputs and
        // nothing can record it.
        pw_properties_set(props, PW_KEY_MEDIA_CLASS, "Audio/Source");
        pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
    } else {
        flags |= PW_STREAM_FLAG_AUTOCONNECT;
        pw_properties_set(props, PW_KEY_MEDIA_TYPE, "Audio");
        pw_properties_set(props, PW_KEY_MEDIA_CATEGORY, "Playback");
        pw_properties_set(props, PW_KEY_MEDIA_ROLE, "Production");
        pw_properties_set(props, PW_KEY_APP_NAME, "CrossPad");
        // The choice is made in CrossPad: not where a mixer once moved the stream to.
        pw_properties_set(props, "state.restore-target", "false");
        if (!cfg.sink.empty()) {
            pw_properties_set(props, PW_KEY_TARGET_OBJECT, cfg.sink.c_str());
            pw_properties_set(props, PW_KEY_NODE_DONT_RECONNECT, "true");
        }
    }

    stream_ = pw_stream_new(ctx.core(), cfg.description.c_str(), props);
    if (!stream_) return false;

    spa_zero(events_);
    events_.version       = PW_VERSION_STREAM_EVENTS;
    events_.process       = &PwProducer::onProcess;
    events_.state_changed = &PwProducer::onStateChanged;
    pw_stream_add_listener(stream_, &listener_, &events_, this);

    uint8_t podBuf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(podBuf, sizeof podBuf);
    struct spa_audio_info_raw info{};
    info.format   = SPA_AUDIO_FORMAT_S16;
    info.rate     = cfg.rate;
    info.channels = 2;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    const struct spa_pod* params[1] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)};
    if (pw_stream_connect(stream_, PW_DIRECTION_OUTPUT, PW_ID_ANY, static_cast<enum pw_stream_flags>(flags),
                          params, 1) < 0) {
        stopLocked();
        return false;
    }

    // PAUSED will do: a source idles until a program links to it.
    struct timespec until;
    pw_thread_loop_get_time(ctx.loop(), &until, 2 * SPA_NSEC_PER_SEC);
    const auto up = [this] {
        const enum pw_stream_state st = pw_stream_get_state(stream_, nullptr);
        return st == PW_STREAM_STATE_PAUSED || st == PW_STREAM_STATE_STREAMING;
    };
    while (!up() && pw_stream_get_state(stream_, nullptr) != PW_STREAM_STATE_ERROR
           && pw_thread_loop_timed_wait_full(ctx.loop(), &until) >= 0) {}
    if (up()) return true;
    stopLocked();
    return false;
}

void PwProducer::stopLocked()
{
    if (!stream_) return;
    spa_hook_remove(&listener_);
    pw_stream_destroy(stream_);
    stream_ = nullptr;
}

void PwProducer::stop()
{
    if (!stream_) return;
    PwContext::Lock lock(PwContext::instance());
    stopLocked();
}

} // namespace crosspad_pc

#endif // __linux__
