/**
 * @file BoardLink.cpp
 * @brief See BoardLink.hpp.
 */
#include "twin/BoardLink.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>

#include "twin/Lockstep.hpp"
#include "crosspad-gui/twin/twin_state.h"
#include "crosspad/live/BoardModel.hpp"
#include "crosspad/live/CardWire.hpp"
#include "crosspad/live/InputWire.hpp"

namespace twin {

namespace {
constexpr uint8_t kRequest = 0x01, kReplyMore = 0x02, kReplyLast = 0x03, kNotify = 0x04, kLockstep = 0x09;
constexpr uint8_t kStatusFrame = 8;       // its telemetry moved: the rest too
constexpr size_t kMaxReply = 2048;        // the board's hold 480
constexpr size_t kMaxSettings = 16384;    // ... and its settings about 3000, in several
constexpr double kKeepaliveMs = 2000, kCheckMs = 1000, kReplyMs = 1500, kLockedMs = 1000, kAgainMs = 500;
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
/// The value of " key=" in a reply line.
std::string value(const std::string& line, const char* key) {
    const size_t at = line.find(key);
    if (at == std::string::npos) return "";
    const size_t from = at + std::char_traits<char>::length(key);
    return line.substr(from, line.find_first_of(" \r\n", from) - from);
}
} // namespace

void BoardLink::text(uint8_t sub, const std::string& verb) {
    std::string m = {'\xF0', 0x7D, 0x1F, (char)sub};
    m += verb;
    m += '\xF7';
    send_(reinterpret_cast<const uint8_t*>(m.data()), m.size());
}

void BoardLink::onMessage(const uint8_t* d, size_t n) {
    if (n < 5 || d[0] != 0xF0 || d[1] != 0x7D || d[2] != 0x1F) return;
    if (d[3] == crosspad::live::kStateSub) {
        crosspad::live::boardModel().apply(d, n);
    } else if (d[3] == crosspad::live::kCardSub) {
        if (onCard) onCard(d, n);
    } else if (d[3] == crosspad::live::kInputSub) {
        if (onInput) onInput(d, n);
    } else if (d[3] == kLockstep) {
        frame(d, n);
        std::lock_guard<std::mutex> g(mutex_);
        lastFrame_ = now_ms();
        askNow_ |= d[4] == kStatusFrame;
    } else if (d[3] == kReplyMore || d[3] == kReplyLast) {
        std::lock_guard<std::mutex> g(mutex_);
        for (size_t i = 4; i + 1 < n; ++i)              // text: it is logged and shown
            incoming_ += d[i] == '\r' || d[i] == '\n' || (d[i] >= 0x20 && d[i] < 0x7F) ? (char)d[i] : '?';
        if (incoming_.size() > kMaxReply) incoming_.clear();
        if (d[3] == kReplyLast) {
            if (replies_.size() < 8) replies_.push_back(std::move(incoming_));
            incoming_.clear();
        }
    }
}

void BoardLink::restart() {
    std::lock_guard<std::mutex> g(mutex_);
    incoming_.clear(); replies_.clear(); queue_.clear();
    sentAt_ = -1;
    keepaliveAt_ = checkAt_ = lastFrame_ = -1e9;
    wasLocked_ = false;
    version_.clear();
}

void BoardLink::request(std::string verb, std::function<void(const std::string&)> done) {
    queue_.push_back({std::move(verb), std::move(done)});
}

/* The settings as the board's NVS holds them, 400 bytes at a time. */
void BoardLink::fetchSettings() {
    request("TWIN_SETTINGS " + std::to_string(settings_.size()), [this](const std::string& r) {
        unsigned total = 0, at = 0;
        int skip = 0;
        if (sscanf(r.c_str(), "TWIN_SETTINGS %u %u %n", &total, &at, &skip) != 2 || !skip || at != settings_.size() ||
            total > kMaxSettings) {
            settings("");
            return;
        }
        const size_t end = r.find_last_not_of("\r\n") + 1;
        const std::string part = end > (size_t)skip ? r.substr((size_t)skip, end - (size_t)skip) : "";
        settings_ += part;
        if (settings_.size() >= total) settings(settings_);
        else if (part.empty()) settings("");
        else fetchSettings();
    });
}

void BoardLink::poll(double nowMs) {
    std::deque<std::string> replies;
    bool askNow, isLocked;
    {
        std::lock_guard<std::mutex> g(mutex_);
        replies.swap(replies_);
        isLocked = nowMs - lastFrame_ < kLockedMs;
        askNow = askNow_;
        askNow_ = false;
    }
    for (const std::string& r : replies) {
        if (sentAt_ < 0 || queue_.empty()) continue;         // too late, or another program's
        // One that gave up is answered after all: not the reply to this one.
        const std::string verb = queue_.front().verb.substr(0, queue_.front().verb.find(' '));
        if (r.rfind(verb, 0) != 0 && r.rfind("ERR", 0) != 0) continue;
        const auto done = std::move(queue_.front().done);
        queue_.pop_front();
        sentAt_ = -1;
        done(r);
    }
    if (sentAt_ >= 0 && nowMs - sentAt_ > kReplyMs) {
        const auto done = std::move(queue_.front().done);
        queue_.pop_front();
        sentAt_ = -1;
        done("");
    }

    if (nowMs - keepaliveAt_ >= kKeepaliveMs) {
        keepaliveAt_ = nowMs;
        if (!isLocked) {
            /* Firmware up to v1.2.1 takes no SysEx after one that lost its F7,
             * until some other status byte: a tune request, which means nothing. */
            const uint8_t tune = 0xF6;
            send_(&tune, 1);
        }
        text(kNotify, "TWIN 1");
    }
    if (isLocked && !wasLocked_) {                            // a (new) lock: the board may have changed under us
        version_.clear();
        checkAt_ = -1e9;
    }
    wasLocked_ = isLocked;
    /* A frame missing: the CrossPad says everything again, asked for once in a
     * while, so that a bad cable does not ask it all the time. */
    lost_ |= crosspad::live::boardModel().takeGap();
    if (lost_ && isLocked && nowMs - againAt_ >= kAgainMs) {
        lost_ = false;
        againAt_ = nowMs;
        text(kNotify, "STATE");
    }
    if (isLocked && queue_.empty() && (askNow || wantCheck() || nowMs - checkAt_ >= kCheckMs)) {
        checkAt_ = nowMs;
        // Asked until it says: a board that has just started answers "not_ready".
        if (version_.empty()) request("TWIN_HELLO", [this](const std::string& r) {
            version_ = value(r, " ver=").substr(0, 40);
            if (version_.empty()) return;
            const std::string caps = "," + value(r, " caps=") + ",";
            tellsState_ = caps.find(",state,") != std::string::npos;
            tellsFiles_ = tellsState_ && caps.find(",files,") != std::string::npos;
            takesInput_ = caps.find(",input,") != std::string::npos;
            ++session_;
            stateBefore_ = crosspad::live::boardModel().revision(crosspad::live::Section::Device);
            // It may have said its state before this side was in step, or be another one.
            if (tellsState_) text(kNotify, "STATE");
            // Firmware from before the state channel: this side's engines, as ever.
            if (!tellsState_) crosspad::live::boardModel().reset();
            // Never the board's own build here (LVGL 9.5): the tree's hash is no measure.
            setSameSources(false);
            setRealBoard(value(r, " src=") != "simulator");
            printf("[twin] the board: %s\n", r.substr(0, r.find_first_of("\r\n")).c_str());
            const std::string proto = value(r, " proto=");
            if (!proto.empty() && atoi(proto.c_str()) != twin_state::kProtocol)
                printf("[twin] it speaks protocol %s, this is %d: update the older one\n", proto.c_str(), twin_state::kProtocol);
        });
        request("TWIN_STATE", [this](const std::string& r) {
            if (r.rfind("TWIN_STATE", 0) == 0) check(r);
            if (wantSettings()) { settings_.clear(); fetchSettings(); }
        });
    }
    if (sentAt_ < 0 && !queue_.empty()) {
        sentAt_ = nowMs;
        text(kRequest, queue_.front().verb);
    }
}

} // namespace twin
