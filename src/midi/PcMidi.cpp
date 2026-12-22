/**
 * @file PcMidi.cpp
 * @brief RtMidi-based MIDI I/O for CrossPad PC simulator
 *
 * Provides Arduino MIDI Library-like API (begin, sendNoteOn, setHandleNoteOn)
 * backed by RtMidi. Implements crosspad::IMidiOutput for crosspad-core integration.
 */

#include "PcMidi.hpp"

#include <cstdlib>
#include <type_traits>
#include <cstdio>
#include <algorithm>
#include <cctype>

static bool containsIgnoreCase(std::string h, std::string n)
{
    std::transform(h.begin(), h.end(), h.begin(), ::tolower);
    std::transform(n.begin(), n.end(), n.begin(), ::tolower);
    return h.find(n) != std::string::npos;
}

// ── Construction / Destruction ───────────────────────────────────────────

PcMidi::PcMidi() = default;

PcMidi::~PcMidi()
{
    end();
}

// ── Lifecycle ────────────────────────────────────────────────────────────

bool PcMidi::begin(unsigned int outPort, unsigned int inPort)
{
    /* A scripted run (Mucha, a HIL workflow) must not open any MIDI port:
     * the keyword finds a real CrossPad on USB, whose pads then play every
     * note the script sends, mid-test on a bench; and an empty keyword (the
     * port watcher's reconnect) takes Midi Through, which feeds every note
     * straight back in. */
    if (std::getenv("CROSSPAD_NO_MIDI")) {
        static bool said = false;
        if (!said) { said = true; printf("[MIDI] off (CROSSPAD_NO_MIDI)\n"); }
        return false;
    }
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    bool anyOpen = false;
    holdsCrossPad_ = hearsCrossPad_ = false;

    // --- Output ---
    std::unique_lock<std::mutex> out(outMutex_);
    try {
        midiOut_ = std::make_unique<RtMidiOut>();
    } catch (RtMidiError& e) {
        printf("[MIDI] Failed to create RtMidiOut: %s\n", e.what());
    }

    if (midiOut_) {
        unsigned int count = midiOut_->getPortCount();
        std::vector<std::string> currentPorts;
        for (unsigned int i = 0; i < count; i++)
            currentPorts.push_back(midiOut_->getPortName(i));

        if (currentPorts != lastOutputPorts_) {
            lastOutputPorts_ = currentPorts;
            printf("[MIDI] Available OUTPUT ports (%u):\n", count);
            for (unsigned int i = 0; i < count; i++) {
                printf("  [%u] %s\n", i, currentPorts[i].c_str());
            }
        }

        if (count > 0 && outPort < count) {
            try {
                midiOut_->openPort(outPort);
                outputOpen_ = true;
                if (containsIgnoreCase(midiOut_->getPortName(outPort), "crosspad")) holdsCrossPad_ = true;
                anyOpen = true;
                printf("[MIDI] Output opened: [%u] %s\n", outPort, midiOut_->getPortName(outPort).c_str());
            } catch (RtMidiError& e) {
                printf("[MIDI] Failed to open output port %u: %s\n", outPort, e.what());
            }
        } else if (count == 0) {
            printf("[MIDI] No output ports available.\n");
        }
    }
    out.unlock();

    // --- Input ---
    try {
        midiIn_ = std::make_unique<RtMidiIn>();
    } catch (RtMidiError& e) {
        printf("[MIDI] Failed to create RtMidiIn: %s\n", e.what());
    }

    if (midiIn_) {
        unsigned int count = midiIn_->getPortCount();
        std::vector<std::string> currentPorts;
        for (unsigned int i = 0; i < count; i++)
            currentPorts.push_back(midiIn_->getPortName(i));

        if (currentPorts != lastInputPorts_) {
            lastInputPorts_ = currentPorts;
            printf("[MIDI] Available INPUT ports (%u):\n", count);
            for (unsigned int i = 0; i < count; i++) {
                printf("  [%u] %s\n", i, currentPorts[i].c_str());
            }
        }

        if (count > 0 && inPort < count) {
            try {
                midiIn_->openPort(inPort);
                midiIn_->setCallback(&PcMidi::rtMidiCallback, this);
                // Ignore SysEx by default (can be changed by user via setHandleSystemExclusive)
                midiIn_->ignoreTypes(true, true, true);
                inputOpen_ = true;
                hearsCrossPad_ = containsIgnoreCase(midiIn_->getPortName(inPort), "crosspad");
                if (hearsCrossPad_) holdsCrossPad_ = true;
                anyOpen = true;
                printf("[MIDI] Input opened: [%u] %s\n", inPort, midiIn_->getPortName(inPort).c_str());
            } catch (RtMidiError& e) {
                printf("[MIDI] Failed to open input port %u: %s\n", inPort, e.what());
            }
        } else if (count == 0) {
            printf("[MIDI] No input ports available.\n");
        }
    }

    // Re-enable SysEx if a handler was already registered (persistent across reconnects)
    if (midiIn_ && inputOpen_ && sysExCb_) {
        midiIn_->ignoreTypes(false, true, true);
    }

    if (!anyOpen) {
        printf("[MIDI] WARNING: No MIDI ports could be opened.\n");
    }

    return anyOpen;
}

/* Windows' built-in synthesizer is an output port on every computer: taken as a
 * fallback it would play every pad a second time, as a General MIDI piano. */
static bool fallbackOutput(const std::string& name)
{
    return name.find("Microsoft GS Wavetable") == std::string::npos;
}

bool PcMidi::beginAutoConnect(const std::string& keyword)
{
    /* A scripted run (Mucha, a HIL workflow) must not open any MIDI port:
     * the keyword finds a real CrossPad on USB, whose pads then play every
     * note the script sends, mid-test on a bench; and an empty keyword (the
     * port watcher's reconnect) takes Midi Through, which feeds every note
     * straight back in. */
    if (std::getenv("CROSSPAD_NO_MIDI")) {
        static bool said = false;
        if (!said) { said = true; printf("[MIDI] off (CROSSPAD_NO_MIDI)\n"); }
        return false;
    }
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    autoConnectKeyword_ = keyword;
    autoConnectFound_   = false;

    // Find best matching output port
    unsigned int outPort = 0;
    bool outFound = false;
    // RtMidi throws when the system has no MIDI backend (no ALSA sequencer,
    // /dev/snd/seq absent); begin() below reports it and opens nothing.
    try {
        RtMidiOut probe;
        unsigned int count = probe.getPortCount();
        for (unsigned int i = 0; i < count; i++) {
            if (containsIgnoreCase(probe.getPortName(i), keyword)) {
                outPort = i;
                outFound = true;
                printf("[MIDI] Auto-connect: found output port [%u] '%s'\n",
                       i, probe.getPortName(i).c_str());
                break;
            }
        }
        if (!outFound) {
            while (outPort < count && !fallbackOutput(probe.getPortName(outPort))) outPort++;
            if (outPort < count)
                printf("[MIDI] Auto-connect: no '%s' output found, falling back to port %u\n", keyword.c_str(), outPort);
        }
    } catch (const RtMidiError& e) {
        printf("[MIDI] Auto-connect: cannot list output ports: %s\n", e.what());
    }

    // Find best matching input port
    unsigned int inPort = 0;
    bool inFound = false;
    try {
        RtMidiIn probe;
        unsigned int count = probe.getPortCount();
        for (unsigned int i = 0; i < count; i++) {
            if (containsIgnoreCase(probe.getPortName(i), keyword)) {
                inPort = i;
                inFound = true;
                printf("[MIDI] Auto-connect: found input port  [%u] '%s'\n",
                       i, probe.getPortName(i).c_str());
                break;
            }
        }
        if (!inFound && count > 0)
            printf("[MIDI] Auto-connect: no '%s' input found, falling back to port 0\n", keyword.c_str());
    } catch (const RtMidiError& e) {
        printf("[MIDI] Auto-connect: cannot list input ports: %s\n", e.what());
    }

    autoConnectFound_ = (outFound || inFound);
    return begin(outPort, inPort);
}

bool PcMidi::reconnect()
{
    // begin() never opens a port under CROSSPAD_NO_MIDI, so the port lists it
    // would compare against are never recorded: every poll saw "changed" and
    // tore down nothing, once a second, forever.
    if (std::getenv("CROSSPAD_NO_MIDI")) return false;

    // Check if port list changed since last connect — if not, skip the
    // expensive teardown/reopen cycle to avoid spamming logs.
    // One pair of probes for every poll: a new RtMidiIn on a computer with no
    // MIDI input prints a warning, and is a new client to ALSA.
    auto ports = [](auto& probe) {
        std::vector<std::string> names;
        try {
            if (!probe) probe.reset(new typename std::decay_t<decltype(probe)>::element_type);
            for (unsigned int i = 0; i < probe->getPortCount(); i++)
                names.push_back(probe->getPortName(i));
        } catch (...) {}
        return names;
    };

    auto currentOut = ports(probeOut_);
    auto currentIn  = ports(probeIn_);

    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    bool portsChanged = (currentOut != lastOutputPorts_) || (currentIn != lastInputPorts_);
    bool outputLost   = !outputOpen_ && std::any_of(currentOut.begin(), currentOut.end(), fallbackOutput);

    // Nothing changed and output still works — skip reconnect
    if (!portsChanged && !outputLost)
        return outputOpen_ || inputOpen_;

    if (portsChanged)
        printf("[MIDI] Port configuration changed, reconnecting...\n");
    else if (outputLost)
        printf("[MIDI] Output lost, reconnecting...\n");

    end();
    return beginAutoConnect(autoConnectKeyword_);
}

void PcMidi::end()
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    holdsCrossPad_ = hearsCrossPad_ = false;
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

unsigned int PcMidi::getOutputPortCount() const
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    return midiOut_ ? midiOut_->getPortCount() : 0;
}

unsigned int PcMidi::getInputPortCount() const
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    return midiIn_ ? midiIn_->getPortCount() : 0;
}

std::string PcMidi::getOutputPortName(unsigned int index) const
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    return midiOut_ ? midiOut_->getPortName(index) : "";
}

std::string PcMidi::getInputPortName(unsigned int index) const
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    return midiIn_ ? midiIn_->getPortName(index) : "";
}

bool PcMidi::isOutputOpen() const
{
    return outputOpen_;
}

bool PcMidi::isInputOpen() const
{
    return inputOpen_;
}

void PcMidi::setAutoConnectKeyword(const std::string& keyword)
{
    std::lock_guard<std::recursive_mutex> life(lifeMutex_);
    autoConnectKeyword_ = keyword;
    // Mark as found if already connected (e.g. connected via saved prefs)
    autoConnectFound_ = (outputOpen_ || inputOpen_);
}

bool PcMidi::isKeywordConnected() const
{
    return autoConnectFound_ && (outputOpen_ || inputOpen_);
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
