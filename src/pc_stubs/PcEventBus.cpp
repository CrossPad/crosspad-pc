/**
 * @file PcEventBus.cpp
 * @brief See PcEventBus.hpp.
 */

#include "pc_stubs/PcEventBus.hpp"

#include "crosspad/audio/NoteTime.hpp"

#include <cstdio>
#include <cstring>

namespace crosspad {

namespace {
constexpr UBaseType_t kQueueLength = 64;
constexpr uint32_t    kTaskStack = 4096;
constexpr UBaseType_t kTaskPriority = 2;
constexpr uint32_t    kPostWaitMs = 100;
} // namespace

PcEventBus::~PcEventBus()
{
    if (!queue_) return;
    vTaskDelete(task_);
    vQueueDelete(queue_);
}

bool PcEventBus::init()
{
    if (queue_) return true;
    queue_ = xQueueCreate(kQueueLength, sizeof(Envelope));
    return xTaskCreate([](void* self) { static_cast<PcEventBus*>(self)->dispatchLoop(); }, "EvtBus", kTaskStack, this,
                       kTaskPriority, &task_) == pdPASS;
}

SubscriptionHandle PcEventBus::subscribe(EventType type, EventHandler handler, void* user_ctx)
{
    return init() ? subs_.add(type, handler, user_ctx) : nullptr;
}

template <typename Data>
bool PcEventBus::post(EventType type, const Data& data)
{
    static_assert(sizeof(Data) <= sizeof(Envelope::data), "an event larger than the queue's items");
    if (!queue_) return false;
    Envelope env = {type, NoteTime::frame(), {}};
    std::memcpy(env.data, &data, sizeof(data));
    if (xQueueSend(queue_, &env, pdMS_TO_TICKS(kPostWaitMs)) == pdPASS) return true;
    printf("[EventBus] Queue full, dropped %s event\n", getEventName(type));
    return false;
}

void PcEventBus::dispatchLoop()
{
    Envelope env;
    while (xQueueReceive(queue_, &env, portMAX_DELAY) == pdPASS) {
        const NoteTime::At at(env.at);
        subs_.dispatch(env.type, env.data);
    }
}

bool PcEventBus::postNoteOn(uint8_t channel, uint8_t note, uint8_t velocity, EventSource source)
{
    return post(EventType::NoteOn, NoteOnData{channel, note, velocity, source});
}

bool PcEventBus::postNoteOff(uint8_t channel, uint8_t note, uint8_t velocity, EventSource source)
{
    return post(EventType::NoteOff, NoteOffData{channel, note, velocity, source});
}

bool PcEventBus::postPadPressed(uint8_t padIdx, bool isOn, uint8_t velocity, EventSource source)
{
    return post(EventType::PadPressed, PadPressedData{padIdx, isOn, velocity, source});
}

bool PcEventBus::postPadReleased(uint8_t padIdx, EventSource source)
{
    return post(EventType::PadReleased, PadReleasedData{padIdx, source});
}

bool PcEventBus::postAppChanged(const char* appName, EventSource source)
{
    AppChangedData data;
    data.setName(appName);
    data.source = source;
    return post(EventType::AppChanged, data);
}

bool PcEventBus::postTempoChanged(float bpm, EventSource source)
{
    return post(EventType::TempoChanged, TempoChangedData{bpm, source});
}

bool PcEventBus::postLiveModeChanged(bool enabled, EventSource source)
{
    return post(EventType::LiveModeChanged, LiveModeChangedData{enabled, source});
}

bool PcEventBus::postGuiUpdateRequired(EventSource source)
{
    return post(EventType::GuiUpdateRequired, source);
}

bool PcEventBus::postSamplePlayback(uint8_t note, uint8_t wavIdx, bool isOn, EventSource source, uint8_t velocity,
                                    int8_t transpose, uint8_t key)
{
    return post(EventType::SamplePlayback, SamplePlaybackData{note, wavIdx, isOn, velocity, source, transpose, key});
}

bool PcEventBus::postMotionGesture(MotionGesture gesture, uint8_t orientation, EventSource source)
{
    return post(EventType::MotionGesture, MotionGestureData{gesture, orientation, source});
}

bool PcEventBus::sendNoteOn(uint8_t channel, uint8_t note, uint8_t velocity, EventSource source)
{
    const NoteOnData data{channel, note, velocity, source};
    subs_.dispatch(EventType::NoteOn, &data);
    return true;
}

bool PcEventBus::sendNoteOff(uint8_t channel, uint8_t note, EventSource source)
{
    const NoteOffData data{channel, note, 0, source};
    subs_.dispatch(EventType::NoteOff, &data);
    return true;
}

} // namespace crosspad
