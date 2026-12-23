#pragma once
/**
 * @file BoardLink.hpp
 * @brief The conversation with the CrossPad being followed.
 *
 * Over whatever carries MIDI messages (Port.hpp): asks for the mirror every
 * 2 s (it lapses after 6), hands its frames to the lockstep, and runs the
 * safety net -- TWIN_STATE every second and whenever the board's telemetry
 * moved, TWIN_SETTINGS when the settings drift, TWIN_HELLO on every (new)
 * lock. The protocol: platform-idf docs/subsystems/twin-protocol.md; the
 * browser's own side of it is crosspad-web-twin web/boardlink.js.
 *
 * Replies carry no id, so one request is out at a time.
 */
#include "crosspad/live/BoardModel.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>

namespace twin {

class BoardLink {
public:
    using Send = std::function<void(const uint8_t*, size_t)>;
    explicit BoardLink(Send send) : send_(std::move(send)) {}

    /// Every message from the board's port. Any thread.
    void onMessage(const uint8_t* d, size_t n);
    /// Every pass of the LVGL task's loop, @p nowMs a steady clock.
    void poll(double nowMs);
    /// The port is new: ask at once, forget what the last board said.
    void restart();
    /// The board's firmware ("v1.2.1"), "" until it has said.
    const std::string& version() const { return version_; }
    /// It has the state channel (crosspad/live/); false until it has said.
    bool tellsState() const { return tellsState_; }
    /// Its card can be read (crosspad/live/CardWire.hpp).
    bool tellsFiles() const { return tellsFiles_; }
    /// It takes inputs (crosspad/live/InputWire.hpp).
    bool takesInput() const { return takesInput_; }
    /// Moves each time a CrossPad has said who it is: a new one, or the same after a pause.
    unsigned session() const { return session_; }
    /// The CrossPad of this session has said itself what device it is: not one before it.
    bool deviceKnown() const { return !version_.empty() && crosspad::live::boardModel().revision(crosspad::live::Section::Device) != stateBefore_; }
    /// The frames of the card channel, on the port's thread.
    std::function<void(const uint8_t*, size_t)> onCard;
    /// ... and what it says of an input.
    std::function<void(const uint8_t*, size_t)> onInput;
    /// Something said to the board that has no answer.
    void notify(const std::string& verb) { text(0x04, verb); }

private:
    void request(std::string verb, std::function<void(const std::string&)> onReply);
    void fetchSettings();
    void text(uint8_t sub, const std::string& verb);

    Send send_;
    std::mutex mutex_;                    // the four below, from the port's thread
    std::string incoming_;                // a reply, maybe in parts
    std::deque<std::string> replies_;
    bool askNow_ = false;
    double lastFrame_ = -1e9;

    struct Pending { std::string verb; std::function<void(const std::string&)> done; };
    std::deque<Pending> queue_;           // the first one is out when sentAt_ >= 0
    double sentAt_ = -1;
    double keepaliveAt_ = -1e9, checkAt_ = -1e9;
    bool wasLocked_ = false, lost_ = false, tellsState_ = false, tellsFiles_ = false, takesInput_ = false;
    unsigned session_ = 0;
    uint32_t stateBefore_ = 0;
    double againAt_ = -1e9;
    std::string settings_, version_;
};

} // namespace twin
