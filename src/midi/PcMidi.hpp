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

    /// The names of the computer's ports. Blocks (100-500 ms on Windows).
    static std::vector<std::string> ports(bool isOut);

    /// Open these ports in place of the open ones, -1 for none. True when one
    /// is open.
    bool begin(int outPort, int inPort);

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

    bool isOutputOpen() const;
    bool isInputOpen() const;

    /// The name of the open port, "" when none is.
    std::string portName(bool isOut) const;

private:
    std::unique_ptr<RtMidiOut> midiOut_;
    std::unique_ptr<RtMidiIn>  midiIn_;

    /* Read on the LVGL thread (the reconnect timer, the jack panel) while
     * another opens and closes the ports. */
    std::atomic<bool> outputOpen_{false};
    std::atomic<bool> inputOpen_{false};

    int outPort_ = -1, inPort_ = -1;

    // Cached port lists — only log when devices change
    std::vector<std::string> lastOutputPorts_;
    std::vector<std::string> lastInputPorts_;

    // Callbacks
    NoteOnCallback        noteOnCb_;
    NoteOffCallback       noteOffCb_;
    ControlChangeCallback ccCb_;
    SysExCallback         sysExCb_;

    // begin(), end() and what reads the RtMidi objects: from several threads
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
