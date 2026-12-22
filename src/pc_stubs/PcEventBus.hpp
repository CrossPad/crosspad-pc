#pragma once

/**
 * @file PcEventBus.hpp
 * @brief The board's IEventBus here: post*() queues for a task of its own,
 *        send*() calls the handlers at once.
 */

#include "freertos/queue.h"
#include "freertos/task.h"

#include "crosspad/event/IEventBus.hpp"
#include "crosspad/event/SubscriptionTable.hpp"

namespace crosspad {

class PcEventBus : public IEventBus {
public:
    ~PcEventBus() override;

    bool init() override;

    SubscriptionHandle subscribe(EventType type, EventHandler handler, void* user_ctx = nullptr) override;
    void unsubscribe(SubscriptionHandle handle) override { subs_.remove(handle); }

    bool postNoteOn(uint8_t channel, uint8_t note, uint8_t velocity, EventSource source) override;
    bool postNoteOff(uint8_t channel, uint8_t note, uint8_t velocity, EventSource source) override;
    bool postPadPressed(uint8_t padIdx, bool isOn, uint8_t velocity, EventSource source = EventSource::PadManager) override;
    bool postPadReleased(uint8_t padIdx, EventSource source = EventSource::PadManager) override;
    bool postAppChanged(const char* appName, EventSource source = EventSource::System) override;
    bool postTempoChanged(float bpm, EventSource source = EventSource::SequencerCallback) override;
    bool postLiveModeChanged(bool enabled, EventSource source = EventSource::System) override;
    bool postGuiUpdateRequired(EventSource source = EventSource::Gui) override;
    bool postSamplePlayback(uint8_t note, uint8_t wavIdx, bool isOn, EventSource source = EventSource::SamplePlayback, uint8_t velocity = 127,
                            int8_t transpose = 0, uint8_t key = kSamplePlaybackOwnKey) override;
    bool postMotionGesture(MotionGesture gesture, uint8_t orientation = 0, EventSource source = EventSource::Imu) override;

    bool sendNoteOn(uint8_t channel, uint8_t note, uint8_t velocity, EventSource source = EventSource::System) override;
    bool sendNoteOff(uint8_t channel, uint8_t note, EventSource source = EventSource::System) override;

private:
    struct Envelope {
        EventType type;
        uint32_t at;   ///< the frame a note made by the poster sounds at (NoteTime): the way here takes nothing from it
        alignas(8) uint8_t data[48];
    };

    template <typename Data>
    bool post(EventType type, const Data& data);
    void dispatchLoop();

    SubscriptionTable subs_;
    QueueHandle_t queue_ = nullptr;
    TaskHandle_t task_ = nullptr;
};

} // namespace crosspad
