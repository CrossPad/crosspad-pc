/**
 * @file PcMidi.cpp
 * @brief RtMidi-based MIDI I/O for CrossPad PC simulator
 *
 * Provides Arduino MIDI Library-like API (begin, sendNoteOn, setHandleNoteOn)
 * backed by RtMidi. Implements crosspad::IMidiOutput for crosspad-core integration.
 */

#include "PcMidi.hpp"

#include <cstdlib>
#include <cstdio>

// ── Construction / Destruction ───────────────────────────────────────────

PcMidi::PcMidi() = default;

PcMidi::~PcMidi()
{
    end();
}

// ── Lifecycle ────────────────────────────────────────────────────────────

/* A scripted run must not open any MIDI port: the keyword finds a real
 * CrossPad on USB, whose pads then play every note the script sends, mid-test
 * on a bench; and port 0 is Midi Through, which feeds every note straight back
 * in. */
static bool midiOff()
{
    static const bool off = [] {
        const bool set = std::getenv("CROSSPAD_NO_MIDI") != nullptr;
        if (set) printf("[MIDI] off (CROSSPAD_NO_MIDI)\n");
        return set;
    }();
    return off;
}

template <class Rt>
static std::vector<std::string> portNames(Rt& rt)
{
    std::vector<std::string> names;
    for (unsigned int i = 0; i < rt.getPortCount(); ++i) names.push_back(rt.getPortName(i));
    return names;
}

std::vector<std::string> PcMidi::ports(bool isOut)
{
    if (midiOff()) return {};
    // One pair for every look: a new RtMidiIn is a new client to ALSA, and on a
    // computer with no MIDI input it prints a warning.
    static std::mutex s_lock;
    static std::unique_ptr<RtMidiOut> s_out;
    static std::unique_ptr<RtMidiIn>  s_in;
    std::lock_guard<std::mutex> lk(s_lock);
    // RtMidi throws when the system has no MIDI backend (no ALSA sequencer).
    try {
        if (isOut) {
            if (!s_out) s_out = std::make_unique<RtMidiOut>();
            return portNames(*s_out);
        }
        if (!s_in) s_in = std::make_unique<RtMidiIn>();
        return portNames(*s_in);
    } catch (const RtMidiError&) {
        return {};
    }
}

/// Open port @p index of a fresh @p rt; the ports are logged when they are not
/// the ones of the last time.
template <class Rt>
static bool openPort(std::unique_ptr<Rt>& rt, const char* what, int index, std::vector<std::string>& known)
{
    try {
        rt = std::make_unique<Rt>();
        std::vector<std::string> now = portNames(*rt);
        if (now != known) {
            known = std::move(now);
            printf("[MIDI] Available %s ports (%zu):\n", what, known.size());
            for (size_t i = 0; i < known.size(); ++i) printf("  [%zu] %s\n", i, known[i].c_str());
        }
        if (index < 0 || (size_t)index >= known.size()) return false;
        rt->openPort((unsigned)index);
        printf("[MIDI] %s opened: [%d] %s\n", what, index, known[index].c_str());
        return true;
    } catch (const RtMidiError& e) {
        printf("[MIDI] Failed to open %s port %d: %s\n", what, index, e.what());
        return false;
    }
}

bool PcMidi::begin(int outPort, int inPort)
{
    if (midiOff()) return false;
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    end();
    {
        std::lock_guard<std::mutex> out(outMutex_);
        outputOpen_ = openPort(midiOut_, "OUTPUT", outPort, lastOutputPorts_);
    }
    inputOpen_ = openPort(midiIn_, "INPUT", inPort, lastInputPorts_);
    if (inputOpen_) {
        midiIn_->setCallback(&PcMidi::rtMidiCallback, this);
        midiIn_->ignoreTypes(!sysExCb_, true, true);   // SysEx only for a handler
    }
    outPort_ = outPort;
    inPort_  = inPort;
    return outputOpen_ || inputOpen_;
}

void PcMidi::end()
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    if (midiIn_) {
        if (inputOpen_) {
            midiIn_->cancelCallback();
            midiIn_->closePort();
        }
        midiIn_.reset();
        inputOpen_ = false;
    }

    std::lock_guard<std::mutex> out(outMutex_);
    if (midiOut_) {
        if (outputOpen_) {
            midiOut_->closePort();
        }
        midiOut_.reset();
        outputOpen_ = false;
    }

}

// ── Output (crosspad::IMidiOutput) ────────────────────────────────────────

bool PcMidi::sendMessage(const std::vector<unsigned char>& msg)
{
    std::lock_guard<std::mutex> lock(outMutex_);
    if (!outputOpen_ || !midiOut_) return false;
    try {
        midiOut_->sendMessage(&msg);
        return true;
    } catch (RtMidiError& e) {
        printf("[MIDI OUT] Send error: %s\n", e.what());
        outputOpen_ = false;  // trigger reconnect timer
        return false;
    }
}

void PcMidi::sendNoteOn(uint8_t note, uint8_t velocity, uint8_t channel)
{
    if (sendMessage({static_cast<unsigned char>(0x90 | (channel & 0x0F)),
                     static_cast<unsigned char>(note & 0x7F),
                     static_cast<unsigned char>(velocity & 0x7F)})) {
        printf("[MIDI OUT] NoteOn  ch=%u note=%u vel=%u\n",
               (channel & 0x0F) + 1, note, velocity);
    }
}

void PcMidi::sendNoteOff(uint8_t note, uint8_t velocity, uint8_t channel)
{
    if (sendMessage({static_cast<unsigned char>(0x80 | (channel & 0x0F)),
                     static_cast<unsigned char>(note & 0x7F),
                     static_cast<unsigned char>(velocity & 0x7F)})) {
        printf("[MIDI OUT] NoteOff ch=%u note=%u vel=%u\n",
               (channel & 0x0F) + 1, note, velocity);
    }
}

void PcMidi::sendNoteOn(uint8_t note, uint8_t channel)
{
    sendNoteOn(note, 127, channel);
}

void PcMidi::sendNoteOff(uint8_t note, uint8_t channel)
{
    sendNoteOff(note, 0, channel);
}

void PcMidi::sendControlChange(uint8_t cc, uint8_t value, uint8_t channel)
{
    if (sendMessage({static_cast<unsigned char>(0xB0 | (channel & 0x0F)),
                     static_cast<unsigned char>(cc & 0x7F),
                     static_cast<unsigned char>(value & 0x7F)})) {
        printf("[MIDI OUT] CC     ch=%u cc=%u val=%u\n",
               (channel & 0x0F) + 1, cc, value);
    }
}

void PcMidi::sendAftertouch(uint8_t note, uint8_t pressure, uint8_t channel)
{
    if (sendMessage({static_cast<unsigned char>(0xA0 | (channel & 0x0F)),
                     static_cast<unsigned char>(note & 0x7F),
                     static_cast<unsigned char>(pressure & 0x7F)})) {
        printf("[MIDI OUT] PolyAT ch=%u note=%u val=%u\n",
               (channel & 0x0F) + 1, note, pressure);
    }
}

void PcMidi::sendProgramChange(uint8_t program, uint8_t channel)
{
    if (sendMessage({static_cast<unsigned char>(0xC0 | (channel & 0x0F)),
                     static_cast<unsigned char>(program & 0x7F)})) {
        printf("[MIDI OUT] PC     ch=%u prog=%u\n", (channel & 0x0F) + 1, program);
    }
}

void PcMidi::sendPitchBend(int16_t value, uint8_t channel)
{
    // 14 bits on the wire, 0x2000 = centred: the Arduino MIDI library's
    // sendPitchBend(int), which the board's outputs use.
    constexpr int kBendCentre = 0x2000;
    constexpr int kBendMax = 0x3FFF;
    int wire = value + kBendCentre;
    if (wire < 0) wire = 0;
    if (wire > kBendMax) wire = kBendMax;
    if (sendMessage({static_cast<unsigned char>(0xE0 | (channel & 0x0F)),
                     static_cast<unsigned char>(wire & 0x7F),
                     static_cast<unsigned char>((wire >> 7) & 0x7F)})) {
        printf("[MIDI OUT] Bend   ch=%u val=%d\n", (channel & 0x0F) + 1, value);
    }
}

void PcMidi::sendSysEx(const uint8_t* frame, size_t len)
{
    if (!frame || len < 2 || frame[0] != 0xF0 || frame[len - 1] != 0xF7) return;
    if (sendMessage(std::vector<unsigned char>(frame, frame + len))) {
        printf("[MIDI OUT] SysEx  %zu bytes\n", len);
    }
}

// ── Input callbacks ──────────────────────────────────────────────────────

void PcMidi::setHandleNoteOn(NoteOnCallback cb)
{
    noteOnCb_ = std::move(cb);
}

void PcMidi::setHandleNoteOff(NoteOffCallback cb)
{
    noteOffCb_ = std::move(cb);
}

void PcMidi::setHandleControlChange(ControlChangeCallback cb)
{
    ccCb_ = std::move(cb);
}

void PcMidi::setHandleSystemExclusive(SysExCallback cb)
{
    sysExCb_ = std::move(cb);
    // Enable SysEx reception when a handler is set
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    if (midiIn_ && inputOpen_) {
        midiIn_->ignoreTypes(false, true, true);
    }
}

// ── Port management ──────────────────────────────────────────────────────

bool PcMidi::isOutputOpen() const
{
    return outputOpen_;
}

bool PcMidi::isInputOpen() const
{
    return inputOpen_;
}

std::string PcMidi::portName(bool isOut) const
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    const int port = isOut ? outPort_ : inPort_;
    if (port < 0 || !(isOut ? outputOpen_ : inputOpen_)) return {};
    return (isOut ? lastOutputPorts_ : lastInputPorts_)[port];
}

// ── RtMidi callback (static → instance dispatch) ─────────────────────────

void PcMidi::rtMidiCallback(double timestamp, std::vector<unsigned char>* message, void* userData)
{
    if (!message || message->empty() || !userData) return;
    auto* self = static_cast<PcMidi*>(userData);
    self->handleMidiMessage(timestamp, *message);
}

void PcMidi::handleMidiMessage(double timestamp, std::vector<unsigned char>& message)
{
    (void)timestamp;

    uint8_t status  = message[0];
    uint8_t type    = status & 0xF0;
    uint8_t channel = status & 0x0F;

    // SysEx (F0 ... F7)
    if (status == 0xF0) {
        if (sysExCb_) {
            sysExCb_(message.data(), static_cast<unsigned>(message.size()));
        }
        return;
    }

    // Channel voice messages (need at least 3 bytes)
    if (message.size() < 3) return;

    uint8_t data1 = message[1];
    uint8_t data2 = message[2];

    switch (type) {
    case 0x90: // Note On
        if (data2 > 0) {
            if (noteOnCb_) noteOnCb_(channel, data1, data2);
        } else {
            // Note On with velocity 0 = Note Off (per MIDI spec)
            if (noteOffCb_) noteOffCb_(channel, data1, data2);
        }
        break;

    case 0x80: // Note Off
        if (noteOffCb_) noteOffCb_(channel, data1, data2);
        break;

    case 0xB0: // Control Change
        if (ccCb_) ccCb_(channel, data1, data2);
        break;

    default:
        break;
    }
}
