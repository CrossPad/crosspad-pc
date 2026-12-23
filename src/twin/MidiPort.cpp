/**
 * @file MidiPort.cpp
 * @brief Port over RtMidi.
 */
#include "twin/Port.hpp"

#ifdef USE_MIDI
#include <RtMidi.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>

namespace twin {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

int findPort(RtMidi& midi, const std::string& match) {
    for (unsigned i = 0; i < midi.getPortCount(); ++i) {
        const std::string n = lower(midi.getPortName(i));
        auto has = [&](const std::string& s) { return n.find(s) != std::string::npos; };
        // Not its second USB, nor what the hub, the simulator's BLE or a view opens here.
        if (has("crosspad") && !has("midi+serial") && !has(" hub") && !has(" ble") && !has(" view") && has(lower(match)))
            return (int)i;
    }
    return -1;
}

class MidiPort final : public Port {
public:
    MidiPort(std::string match, Receive receive) : match_(std::move(match)), receive_(std::move(receive)) {}

    bool open(bool& busy) {
        const int in = findPort(in_, match_), out = findPort(out_, match_);
        if (in < 0 || out < 0) return false;
        name_ = in_.getPortName((unsigned)in);
        busy = true;
        in_.setCallback([](double, std::vector<unsigned char>* m, void* self) {
            if (m && !m->empty() && m->size() <= kMaxMessage) static_cast<MidiPort*>(self)->receive_(m->data(), m->size());
        }, this);
        in_.ignoreTypes(false, true, true);
        in_.openPort((unsigned)in, "CrossPad view in");
        out_.openPort((unsigned)out, "CrossPad view out");
        busy = !in_.isPortOpen() || !out_.isPortOpen();
        return !busy;
    }
    void send(const uint8_t* d, size_t n) override {
        try { out_.sendMessage(d, n); } catch (RtMidiError&) { broken_ = true; }
    }
    bool alive() override {
        if (broken_) return false;
        try { return findPort(in_, name_) >= 0; } catch (RtMidiError&) { return false; }
    }
    std::string name() const override {
        // ALSA: "<client>:<port> <numbers>"
        const size_t colon = name_.find(':');
        const std::string n = colon == std::string::npos ? name_ : name_.substr(colon + 1);
        const size_t numbers = n.find_last_of(' ');
        return numbers != std::string::npos && n.find(':', numbers) != std::string::npos ? n.substr(0, numbers) : n;
    }

private:
    const std::string match_;
    Receive receive_;
    RtMidiIn in_{RtMidi::UNSPECIFIED, "CrossPad view"};
    RtMidiOut out_{RtMidi::UNSPECIFIED, "CrossPad view"};
    std::string name_;
    bool broken_ = false;
};

} // namespace

std::unique_ptr<Port> openMidiPort(const std::string& match, Port::Receive receive, bool& busy) {
    busy = false;
    try {
        auto p = std::make_unique<MidiPort>(match, std::move(receive));
        if (p->open(busy)) return p;
    } catch (RtMidiError& e) {
        static std::string said;                      // asked every second: once is enough
        if (said != e.what()) printf("[follow] MIDI: %s\n", (said = e.what()).c_str());
    }
    return nullptr;
}

bool midiPortThere() {
    try {
        RtMidiIn in(RtMidi::UNSPECIFIED, "CrossPad view");
        RtMidiOut out(RtMidi::UNSPECIFIED, "CrossPad view");
        return findPort(in, "") >= 0 && findPort(out, "") >= 0;
    } catch (RtMidiError&) { return false; }
}

} // namespace twin
#else
namespace twin {
std::unique_ptr<Port> openMidiPort(const std::string&, Port::Receive, bool&) { return nullptr; }
bool midiPortThere() { return false; }
} // namespace twin
#endif
