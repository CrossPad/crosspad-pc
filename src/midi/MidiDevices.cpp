/**
 * @file MidiDevices.cpp
 * @brief See MidiDevices.hpp.
 */

#include "MidiDevices.hpp"

#include "DevicePrefs.hpp"
#include "pc_stubs/GuiThread.hpp"
#include "stm32_emu/Stm32EmuWindow.hpp"

#include "crosspad/pad/PadManager.hpp"
#include "crosspad/protocol/Stm32MessageHandler.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <thread>
#include <vector>

static PcMidi midi;
static Stm32EmuWindow* s_window = nullptr;
static crosspad::Stm32MessageHandler* s_stm32 = nullptr;

namespace midi_devices {

PcMidi& usb() { return midi; }

/// Find port index by name substring (case-insensitive).
int findMidiPortByName(const std::string& name, bool isOutput) {
    if (name.empty()) return -1;

    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

    // RtMidi throws when the system has no MIDI backend (no ALSA sequencer):
    // then no port matches.
    try {
        if (isOutput) {
            RtMidiOut probe;
            for (unsigned int i = 0; i < probe.getPortCount(); i++) {
                std::string pn = probe.getPortName(i);
                std::string pnLower = pn;
                std::transform(pnLower.begin(), pnLower.end(), pnLower.begin(), ::tolower);
                if (pnLower.find(lower) != std::string::npos || lower.find(pnLower) != std::string::npos
                    || pn == name) {
                    return (int)i;
                }
            }
        } else {
            RtMidiIn probe;
            for (unsigned int i = 0; i < probe.getPortCount(); i++) {
                std::string pn = probe.getPortName(i);
                std::string pnLower = pn;
                std::transform(pnLower.begin(), pnLower.end(), pnLower.begin(), ::tolower);
                if (pnLower.find(lower) != std::string::npos || lower.find(pnLower) != std::string::npos
                    || pn == name) {
                    return (int)i;
                }
            }
        }
    } catch (const RtMidiError& e) {
        printf("[MIDI] cannot list %s ports: %s\n", isOutput ? "output" : "input", e.what());
    }
    return -1;
}

void setup(Stm32EmuWindow& window, crosspad::Stm32MessageHandler& stm32)
{
    s_window = &window;
    s_stm32 = &stm32;
    // The handlers before the ports open: RtMidi's thread calls them from the
    // first message on.
    midi.setHandleNoteOn([](uint8_t channel, uint8_t note, uint8_t velocity) {
        printf("[MIDI IN] NoteOn  ch=%u note=%u vel=%u\n", channel + 1, note, velocity);
        struct D { uint8_t ch, note, vel; };
        auto* d = new D{channel, note, velocity};
        pc_gui::post([](void* ud) {
            auto* n = static_cast<D*>(ud);
            auto& pm = crosspad::getPadManager();
            uint8_t padIdx = pm.getPadForMidiNote(n->note);
            if (padIdx < 16) pm.handlePadPress(padIdx, n->vel);
            else pm.handleMidiNoteOn(n->ch, n->note, n->vel);
            delete n;
        }, d);
    });
    midi.setHandleNoteOff([](uint8_t channel, uint8_t note, uint8_t velocity) {
        printf("[MIDI IN] NoteOff ch=%u note=%u vel=%u\n", channel + 1, note, velocity);
        struct D { uint8_t ch, note; };
        auto* d = new D{channel, note};
        pc_gui::post([](void* ud) {
            auto* n = static_cast<D*>(ud);
            auto& pm = crosspad::getPadManager();
            uint8_t padIdx = pm.getPadForMidiNote(n->note);
            if (padIdx < 16) pm.handlePadRelease(padIdx);
            else pm.handleMidiNoteOff(n->ch, n->note);
            delete n;
        }, d);
    });
    /* Like the notes, on the LVGL thread: the encoder's state is what the
     * emulator's timer draws and turns into LVGL key events, and a SysEx frame
     * drives the PadManager, its LEDs and the event bus -- a FreeRTOS queue,
     * which a thread outside the scheduler must not touch at all. */
    midi.setHandleControlChange([](uint8_t channel, uint8_t cc, uint8_t value) {
        printf("[MIDI IN] CC      ch=%u cc=%u  val=%u\n", channel + 1, cc, value);
        if (channel != 0 || (cc != 1 && cc != 64)) return;
        struct D { uint8_t cc, value; };
        pc_gui::post([](void* ud) {
            auto* d = static_cast<D*>(ud);
            if (d->cc == 1) s_window->handleEncoderCC(d->value, 31, 18);
            else            s_window->handleEncoderPress(d->value >= 64);
            delete d;
        }, new D{cc, value});
    });
    midi.setHandleSystemExclusive([](uint8_t* data, unsigned size) {
        auto* frame = new std::vector<uint8_t>(data, data + size);
        pc_gui::post([](void* ud) {
            auto* f = static_cast<std::vector<uint8_t>*>(ud);
            s_stm32->handleMessage(f->data(), static_cast<unsigned>(f->size()));
            delete f;
        }, frame);
    });
}

void open()
{
    int outPort = findMidiPortByName(s_devicePrefs.midiOut, true);
    int inPort  = findMidiPortByName(s_devicePrefs.midiIn, false);

    if (outPort >= 0 && inPort >= 0) {
        midi.begin((unsigned)outPort, (unsigned)inPort);
        midi.setAutoConnectKeyword("CrossPad");
        printf("[MIDI] Connected from saved prefs: out=%d in=%d\n", outPort, inPort);
    } else {
        midi.beginAutoConnect("CrossPad");
    }
}

void watch(EmuJackPanel& panel)
{
    static EmuJackPanel* s_panel;
    s_panel = &panel;
    // Periodic MIDI reconnect check (3s).
    // IMPORTANT: RtMidi port enumeration is BLOCKING (100-500ms on Windows).
    // We only check connection state on the LVGL thread — the actual reconnect
    // (with its blocking enumeration) runs on a background thread.
    static std::atomic<bool> s_midiReconnecting{false};
    lv_timer_create([](lv_timer_t*) {
        // Reconnect if output died, OR if we don't have a keyword match
        // (a new CrossPad device may have appeared). reconnect() itself
        // short-circuits if nothing changed, so this is cheap.
        bool needsReconnect = !midi.isOutputOpen() || !midi.isKeywordConnected();
        if (needsReconnect && !s_midiReconnecting.load()) {
            s_midiReconnecting.store(true);
            std::thread([]() {
                midi.reconnect();
                s_midiReconnecting.store(false);
            }).detach();
        }

        // Update jack panel from current MIDI state (no enumeration — just read cached names)
        auto& jp = *s_panel;
        jp.setConnected(EmuJackPanel::MIDI_OUT, midi.isOutputOpen());
        jp.setConnected(EmuJackPanel::MIDI_IN, midi.isInputOpen());
    }, 3000, nullptr);
}

} // namespace midi_devices
