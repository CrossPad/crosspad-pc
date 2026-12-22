#pragma once

/**
 * @file PcMidi.hpp
 * @brief Arduino MIDI Library-like interface for PC simulator, backed by RtMidi.
 *
 * Mirrors the MidiInterface API used in 2playerCrosspad (begin, sendNoteOn,
 * setHandleNoteOn, etc.) and implements crosspad::IMidiOutput for integration
 * with crosspad-core's PadManager / EventBus.
 *
 * Backend: RtMidi with Windows Multimedia (winmm) on Windows.
 */

#include <crosspad/midi/IMidiOutput.hpp>
#include <RtMidi.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class PcMidi : public crosspad::IMidiOutput {
public:
    // ── Callback types (Arduino MIDI Library pattern) ────────────────────

    using NoteOnCallback        = std::function<void(uint8_t channel, uint8_t note, uint8_t velocity)>;
    using NoteOffCallback       = std::function<void(uint8_t channel, uint8_t note, uint8_t velocity)>;
    using ControlChangeCallback = std::function<void(uint8_t channel, uint8_t cc, uint8_t value)>;
    using SysExCallback         = std::function<void(uint8_t* data, unsigned size)>;

    PcMidi();
    ~PcMidi();

    // Non-copyable
    PcMidi(const PcMidi&) = delete;
    PcMidi& operator=(const PcMidi&) = delete;

    // ── Lifecycle (Arduino-style) ────────────────────────────────────────

    /**
     * @brief Initialize MIDI. Lists available ports and opens specified indices.
     * @param outPort Output port index (default 0 = first available)
     * @param inPort  Input port index (default 0 = first available)
     * @return true if at least one port was opened
     */
    bool begin(unsigned int outPort = 0, unsigned int inPort = 0);

    /**
     * @brief Auto-connect to the first port whose name contains @p keyword
     *        (case-insensitive). Falls back to port 0 if no match is found.
     * @param keyword  Substring to search for in port names (e.g. "CrossPad")
     * @return true if at least one port was opened
     */
    bool beginAutoConnect(const std::string& keyword = "CrossPad");

    /**
     * @brief Close all ports and try auto-connect again using the last keyword.
     * @return true if at least one port was (re)opened
     */
    bool reconnect();

    /// Close all ports and release resources
    void end();

    // ── crosspad::IMidiOutput overrides (channel 0-based) ────────────────

    void sendNoteOn(uint8_t note, uint8_t velocity, uint8_t channel) override;
    void sendNoteOff(uint8_t note, uint8_t velocity, uint8_t channel) override;
    void sendNoteOn(uint8_t note, uint8_t channel) override;   // velocity = 127
    void sendNoteOff(uint8_t note, uint8_t channel) override;  // velocity = 0
    void sendControlChange(uint8_t cc, uint8_t value, uint8_t channel) override;
    void sendAftertouch(uint8_t note, uint8_t pressure, uint8_t channel) override;   // polyphonic
    void sendProgramChange(uint8_t program, uint8_t channel) override;
    void sendPitchBend(int16_t value, uint8_t channel) override;   // -8192..8191, 0 centred
    void sendSysEx(const uint8_t* frame, size_t len) override;     // whole frame, F0..F7

    // ── Input callbacks (Arduino-style setHandle*) ───────────────────────

    void setHandleNoteOn(NoteOnCallback cb);
    void setHandleNoteOff(NoteOffCallback cb);
    void setHandleControlChange(ControlChangeCallback cb);
    void setHandleSystemExclusive(SysExCallback cb);

    // ── Port management ──────────────────────────────────────────────────

    unsigned int getOutputPortCount() const;
    unsigned int getInputPortCount() const;
    std::string getOutputPortName(unsigned int index) const;
    std::string getInputPortName(unsigned int index) const;

    bool isOutputOpen() const;
    bool isInputOpen() const;

    /// Set the keyword used by reconnect() without triggering a connection.
    void setAutoConnectKeyword(const std::string& keyword);

    /// A port of a CrossPad is open.
    bool holdsCrossPad() const { return holdsCrossPad_; }
    /// The open input is a CrossPad's.
    bool hearsCrossPad() const { return hearsCrossPad_; }

    /// Returns true if the last beginAutoConnect() found a port matching the keyword.
    bool isKeywordConnected() const;

private:
    std::unique_ptr<RtMidiOut> midiOut_;
    std::unique_ptr<RtMidiIn>  midiIn_;
    std::unique_ptr<RtMidiOut> probeOut_;   // reconnect()'s, for listing
    std::unique_ptr<RtMidiIn>  probeIn_;

    /* Read on the LVGL thread (the reconnect timer, the jack panel) while the
     * reconnect thread opens and closes the ports. */
    std::atomic<bool> outputOpen_{false};
    std::atomic<bool> inputOpen_{false};

    std::atomic<bool> holdsCrossPad_{false}, hearsCrossPad_{false};

    std::string autoConnectKeyword_;
    std::atomic<bool> autoConnectFound_{false};   // true when keyword match was found

    // Cached port lists — only log when devices change
    std::vector<std::string> lastOutputPorts_;
    std::vector<std::string> lastInputPorts_;

    // Callbacks
    NoteOnCallback        noteOnCb_;
    NoteOffCallback       noteOffCb_;
    ControlChangeCallback ccCb_;
    SysExCallback         sysExCb_;

    /* begin/end/reconnect and everything that reads the RtMidi objects: the
     * reconnect timer runs reconnect() on a thread of its own, the jack panel
     * begin() and end() and the port lists on the LVGL thread. The RtMidiOut
     * one of them was using was the one the other had just freed. */
    mutable std::recursive_mutex lifeMutex_;

    // midiOut_ and outputOpen_ between a send and the port being replaced;
    // taken after lifeMutex_, never before it
    std::mutex outMutex_;

    // One message to the output port, under outMutex_; false (and the port
    // marked closed for the reconnect timer) when RtMidi refuses it.
    bool sendMessage(const std::vector<unsigned char>& msg);

    // RtMidi static callback (dispatches to instance)
    static void rtMidiCallback(double timestamp, std::vector<unsigned char>* message, void* userData);
    void handleMidiMessage(double timestamp, std::vector<unsigned char>& message);
};
