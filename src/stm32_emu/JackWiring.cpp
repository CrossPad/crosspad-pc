/**
 * @file JackWiring.cpp
 * @brief See JackWiring.hpp.
 */

#include "JackWiring.hpp"

#include "DevicePrefs.hpp"
#include "InstanceEnv.hpp"
#include "crosspad_app.hpp"
#include "pc_stubs/GuiThread.hpp"
#include "pc_stubs/pc_platform.h"
#include "remote/RemoteControl.hpp"
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "uart/PcUart.hpp"
#ifdef USE_AUDIO
#include "audio/AudioDevices.hpp"
#include "audio/AudioEngine.hpp"
#include "crosspad-gui/components/vu_meter.h"
#include "crosspad/audio/PeakMeter.hpp"
#endif
#ifdef USE_MIDI
#include "midi/MidiDevices.hpp"
#endif

#include "crosspad/platform/PlatformCapabilities.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

static Stm32EmuWindow* s_window = nullptr;
#ifdef USE_MIDI
static PcMidi& midi = midi_devices::usb();
using midi_devices::findMidiPortByName;
#endif

// Carries a completed device switch from the worker thread back to the LVGL
// thread, where the jack-panel widgets may be touched.
struct AudioJackUiResult {
    int         jackId;
    bool        connected;
    std::string label;
};
/// What the jacks' lists show; UI thread (filled before the panel's).
static std::vector<std::string> s_bootOutNames;
static std::vector<std::string> s_bootInNames;

/// Find dropdown index (1-based, 0 = None) for a device name.
static int findDropdownIndex(const std::vector<std::string>& list, const std::string& name) {
    if (name.empty()) return 0;
    for (size_t i = 1; i < list.size(); i++) {
        if (list[i] == name) return (int)i;
    }
    return 0;
}

/// Show a slot's device in the jack panel: the cable, the name and the line of
/// the list. From any thread.
static void postJack(EmuJackPanel::JackId jack, bool connected, std::string label) {
    auto* res = new AudioJackUiResult{jack, connected, std::move(label)};
    pc_gui::post([](void* ud) {
        auto* r = static_cast<AudioJackUiResult*>(ud);
        auto& jp = s_window->getJackPanel();
        const auto id = static_cast<EmuJackPanel::JackId>(r->jackId);
        jp.setConnected(id, r->connected);
        jp.setDeviceName(id, r->label);
        const bool isOut = id == EmuJackPanel::AUDIO_OUT1 || id == EmuJackPanel::AUDIO_OUT2;
        const auto& names = isOut ? s_bootOutNames : s_bootInNames;
        jp.setDeviceList(id, names, findDropdownIndex(names, r->label));
        delete r;
    }, res);
}

/// The jack of audio slot 0/1.
static EmuJackPanel::JackId audioJack(bool isOut, int slot) {
    if (isOut) return slot == 0 ? EmuJackPanel::AUDIO_OUT1 : EmuJackPanel::AUDIO_OUT2;
    return slot == 0 ? EmuJackPanel::AUDIO_IN1 : EmuJackPanel::AUDIO_IN2;
}

/// The ports the USB jack's list shows, in its order; LVGL thread.
static std::vector<std::string> s_usbShown;

/// Bring the USB jack up to date: its cable, its device and the list of ports,
/// each by the name its device gives, the port beside it. LVGL thread.
static void showUsbJack() {
    auto& jp = s_window->getJackPanel();
    const std::string open = pc_platform_get_uart().isOpen() ? pc_platform_get_uart().getPortName() : std::string{};
    auto nameOf = [](const std::string& port) {
        std::string name = PcUart::describePort(port);
        return name.empty() ? port : name;
    };
    s_usbShown = PcUart::enumeratePorts();
    std::vector<std::string> names{"(None)"}, details{""};
    int current = 0;
    for (const auto& port : s_usbShown) {
        names.push_back(nameOf(port));
        details.push_back(names.back() == port ? std::string{} : port.substr(port.find_last_of('/') + 1));
        if (port == open) current = static_cast<int>(names.size()) - 1;
    }
    jp.setDeviceList(EmuJackPanel::USB, names, current, details);
    jp.setDeviceName(EmuJackPanel::USB, open.empty() ? open : nameOf(open));
    jp.setConnected(EmuJackPanel::USB, !open.empty());
}


namespace jack_wiring {

#ifdef USE_AUDIO
void listAudioDevices()
{
    s_bootOutNames = audio_devices::refreshOutUiCache();
    s_bootInNames  = audio_devices::refreshInUiCache();
}
#endif

void start(Stm32EmuWindow& window)
{
    s_window = &window;
    /* ── Jack panel wiring ────────────────────────────────────────────── */
    {
        auto& jp = s_window->getJackPanel();

#ifdef USE_AUDIO
        // What each slot plays or hears, and whether it is open
        std::string outLabel[2], inLabel[2];
        for (int slot = 0; slot < 2; ++slot) {
            const auto out = audio_devices::slotView(true, slot), in = audio_devices::slotView(false, slot);
            outLabel[slot] = out.label;
            inLabel[slot]  = in.label;
            jp.setDeviceName(audioJack(true, slot), out.label);
            jp.setConnected(audioJack(true, slot), out.connected);
            jp.setDeviceName(audioJack(false, slot), in.label);
            jp.setConnected(audioJack(false, slot), in.connected);
        }

        // Populate device lists for all audio jacks. refreshOut/InUiCache
        // fill the caches the selection callback resolves against, so the
        // list shown and the list clicked are byte-for-byte the same.
        {
            const auto& outNames = s_bootOutNames;
            jp.setDeviceList(EmuJackPanel::AUDIO_OUT1, outNames,
                             findDropdownIndex(outNames, outLabel[0]));
            jp.setDeviceList(EmuJackPanel::AUDIO_OUT2, outNames,
                             findDropdownIndex(outNames, outLabel[1]));

            const auto& inNames = s_bootInNames;
            for (int slot = 0; slot < 2; ++slot)
                jp.setDeviceList(audioJack(false, slot), inNames,
                                 findDropdownIndex(inNames, inLabel[slot]));
        }
#ifdef USE_VIRTUAL_AUDIO
        if (crosspad_pc::instance::audioEnabled()) audio_devices::routeWatchStart();
#endif
#endif

#ifdef USE_MIDI
        // Populate MIDI port lists and set selected device
        {
            std::vector<std::string> midiOutPorts;
            midiOutPorts.push_back("(None)");
            int outSelected = 0;
            for (unsigned int i = 0; i < midi.getOutputPortCount(); i++) {
                std::string name = midi.getOutputPortName(i);
                midiOutPorts.push_back(name);
                if (midi.isOutputOpen() && name == s_devicePrefs.midiOut)
                    outSelected = (int)i + 1; // +1 for "(None)" at index 0
            }
            // If no saved pref match but output is open, find by auto-connect
            if (outSelected == 0 && midi.isOutputOpen()) {
                for (unsigned int i = 0; i < midi.getOutputPortCount(); i++) {
                    std::string name = midi.getOutputPortName(i);
                    std::string lower = name;
                    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                    if (lower.find("crosspad") != std::string::npos) {
                        outSelected = (int)i + 1;
                        break;
                    }
                }
            }
            jp.setDeviceList(EmuJackPanel::MIDI_OUT, midiOutPorts, outSelected);
            if (outSelected > 0) {
                jp.setDeviceName(EmuJackPanel::MIDI_OUT, midiOutPorts[outSelected]);
                jp.setConnected(EmuJackPanel::MIDI_OUT, true);
            }

            std::vector<std::string> midiInPorts;
            midiInPorts.push_back("(None)");
            int inSelected = 0;
            for (unsigned int i = 0; i < midi.getInputPortCount(); i++) {
                std::string name = midi.getInputPortName(i);
                midiInPorts.push_back(name);
                if (midi.isInputOpen() && name == s_devicePrefs.midiIn)
                    inSelected = (int)i + 1;
            }
            if (inSelected == 0 && midi.isInputOpen()) {
                for (unsigned int i = 0; i < midi.getInputPortCount(); i++) {
                    std::string name = midi.getInputPortName(i);
                    std::string lower = name;
                    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                    if (lower.find("crosspad") != std::string::npos) {
                        inSelected = (int)i + 1;
                        break;
                    }
                }
            }
            jp.setDeviceList(EmuJackPanel::MIDI_IN, midiInPorts, inSelected);
            if (inSelected > 0) {
                jp.setDeviceName(EmuJackPanel::MIDI_IN, midiInPorts[inSelected]);
                jp.setConnected(EmuJackPanel::MIDI_IN, true);
            }
        }
#endif

        // USB/UART — auto-connect
        {
            // Auto-connect: saved port first, then VID/PID detection
            bool connected = false;
            auto baud = static_cast<PcUart::BaudRate>(s_devicePrefs.uartBaud);

            if (!s_devicePrefs.uartPort.empty()) {
                connected = pc_platform_get_uart().open(s_devicePrefs.uartPort, baud);
            }

            if (!connected && pc_platform_get_usb_autoconnect()) {
                auto crosspadPorts = PcUart::findPortsByVidPid(
                    PcUart::CROSSPAD_VID, PcUart::CROSSPAD_PID);
                for (auto& port : crosspadPorts) {
                    if (pc_platform_get_uart().open(port, baud)) {
                        setDevicePrefs([&](DevicePreferences& p) { p.uartPort = port; });
                        saveDevicePrefs();
                        printf("[USB] Auto-connected CrossPad on %s\n", port.c_str());
                        connected = true;
                        break;
                    }
                }
            }

            if (connected) crosspad::addPlatformCapability(crosspad::Capability::Usb);
            showUsbJack();
        }
        // ports come and go: listed anew each time
        jp.setOnListOpening([](int jackId) {
            if (jackId == EmuJackPanel::USB) showUsbJack();
        });

        // Device selection callback — handles all jack types
        jp.setOnDeviceSelected([](int jackId, unsigned int deviceIndex) {
            auto& jp = s_window->getJackPanel();

            switch (jackId) {
#ifdef USE_AUDIO
            case EmuJackPanel::AUDIO_OUT1:
            case EmuJackPanel::AUDIO_OUT2:
            case EmuJackPanel::AUDIO_IN1:
            case EmuJackPanel::AUDIO_IN2: {
                // Opening an ALSA/PulseAudio device blocks for 100–500 ms; doing
                // it inline here froze the whole UI (this callback runs on the
                // LVGL thread). Run the switch on a worker thread and push the
                // result back with pc_gui::post() so only widget mutation — which
                // must stay on the LVGL thread — happens there. The pick is
                // the label the dropdown showed at that position, resolved by
                // name: positions shift whenever a list is rebuilt.
                const bool isOut = (jackId == EmuJackPanel::AUDIO_OUT1 ||
                                    jackId == EmuJackPanel::AUDIO_OUT2);
                const int  slot  = (jackId == EmuJackPanel::AUDIO_OUT1 ||
                                    jackId == EmuJackPanel::AUDIO_IN1) ? 0 : 1;
                const auto& shown = isOut ? s_bootOutNames : s_bootInNames;
                std::string pick;
                if (deviceIndex > 0 && deviceIndex < shown.size()) pick = shown[deviceIndex];
                std::thread([jackId, slot, isOut, pick]() {
                    std::string label;
                    bool connected = isOut ? audio_devices::appAudioOutSelect(slot, pick, label)
                                           : audio_devices::appAudioInSelect(slot, pick, label);
                    // A refused pick leaves the slot on another output: the
                    // panel shows which.
                    postJack(static_cast<EmuJackPanel::JackId>(jackId), connected, std::move(label));
                }).detach();
                break;
            }
#endif

#ifdef USE_MIDI
            case EmuJackPanel::MIDI_OUT: {
                if (deviceIndex == 0) {
                    printf("[JackPanel] MIDI OUT disconnected\n");
                    jp.setConnected(EmuJackPanel::MIDI_OUT, false);
                    jp.setDeviceName(EmuJackPanel::MIDI_OUT, "");
                    setDevicePrefs([&](DevicePreferences& p) { p.midiOut.clear(); });
                } else {
                    unsigned int newOut = deviceIndex - 1;
                    // Preserve current input port
                    int curIn = findMidiPortByName(s_devicePrefs.midiIn, false);
                    midi.end();
                    midi.begin(newOut, curIn >= 0 ? (unsigned)curIn : 0);
                    jp.setConnected(EmuJackPanel::MIDI_OUT, midi.isOutputOpen());
                    if (midi.isOutputOpen()) {
                        std::string name = midi.getOutputPortName(newOut);
                        jp.setDeviceName(EmuJackPanel::MIDI_OUT, name);
                        setDevicePrefs([&](DevicePreferences& p) { p.midiOut = name; });
                    }
                }
                saveDevicePrefs();
                break;
            }
            case EmuJackPanel::MIDI_IN: {
                if (deviceIndex == 0) {
                    printf("[JackPanel] MIDI IN disconnected\n");
                    jp.setConnected(EmuJackPanel::MIDI_IN, false);
                    jp.setDeviceName(EmuJackPanel::MIDI_IN, "");
                    setDevicePrefs([&](DevicePreferences& p) { p.midiIn.clear(); });
                } else {
                    unsigned int newIn = deviceIndex - 1;
                    // Preserve current output port
                    int curOut = findMidiPortByName(s_devicePrefs.midiOut, true);
                    midi.end();
                    midi.begin(curOut >= 0 ? (unsigned)curOut : 0, newIn);
                    jp.setConnected(EmuJackPanel::MIDI_IN, midi.isInputOpen());
                    if (midi.isInputOpen()) {
                        std::string name = midi.getInputPortName(newIn);
                        jp.setDeviceName(EmuJackPanel::MIDI_IN, name);
                        setDevicePrefs([&](DevicePreferences& p) { p.midiIn = name; });
                    }
                }
                saveDevicePrefs();
                break;
            }
#endif

            case EmuJackPanel::USB: {
                pc_platform_get_uart().close();
                std::string port;
                if (deviceIndex > 0 && deviceIndex <= s_usbShown.size()) port = s_usbShown[deviceIndex - 1];
                if (port.empty()) {
                    printf("[JackPanel] USB/UART disconnected\n");
                    setDevicePrefs([&](DevicePreferences& p) { p.uartPort.clear(); });
                    crosspad::removePlatformCapability(crosspad::Capability::Usb);
                } else if (pc_platform_get_uart().open(port, static_cast<PcUart::BaudRate>(s_devicePrefs.uartBaud))) {
                    setDevicePrefs([&](DevicePreferences& p) { p.uartPort = port; });
                    crosspad::addPlatformCapability(crosspad::Capability::Usb);
                }
                showUsbJack();
                saveDevicePrefs();
                break;
            }

            default:
                break;
            }
        });
    }

#ifdef USE_AUDIO
    // Hand the audio-device list/select entry points to the remote-control
    // server so the simulator can be driven through the same audio-selector
    // path the Jack panel uses — the sim's equivalent of an AUDIO_* CDC verb.
    audio_devices::setOnSlotChanged([](bool isOut, int slot, bool connected, std::string label) {
        postJack(audioJack(isOut, slot), connected, std::move(label));
    });
    remote::set_audio_device_ctl({ audio_devices::refreshOutUiCache, audio_devices::refreshInUiCache,
        [](int slot, int index, std::string& label) {
            const bool ok = audio_devices::appAudioOutSelectIdx(slot, index, label);
            postJack(audioJack(true, slot), ok, label);
            return ok;
        },
        [](int slot, int index, std::string& label) {
            const bool ok = audio_devices::appAudioInSelectIdx(slot, index, label);
            postJack(audioJack(false, slot), ok, label);
            return ok;
        } });
#endif

#ifdef USE_AUDIO
    // ── VU meter timer: feed levels to jack panel bars + main VU meter ──
    static crosspad::PeakMeter s_vuMeter(238);    // main VU (slower decay)
    static crosspad::PeakMeter s_jpOut1(230);      // jack panel OUT1
    static crosspad::PeakMeter s_jpOut2(230);      // jack panel OUT2
    static crosspad::PeakMeter s_jpIn1(230);       // jack panel IN1
    static crosspad::PeakMeter s_jpIn2(230);       // jack panel IN2

    lv_timer_create([](lv_timer_t*) {
        auto& jp = s_window->getJackPanel();

        // OUT1 levels → main VU meter + jack panel
        {
            int16_t rawL, rawR;
            audio_devices::outputOf(0).getOutputLevel(rawL, rawR);
            s_vuMeter.update(rawL, rawR);
            crosspad_gui::vu_set_levels(s_vuMeter.left(), s_vuMeter.right());
            s_jpOut1.update(rawL, rawR);
            jp.setLevel(EmuJackPanel::AUDIO_OUT1, s_jpOut1.left(), s_jpOut1.right());
        }

        // OUT2 levels → jack panel
        {
            int16_t rawL, rawR;
            audio_devices::outputOf(1).getOutputLevel(rawL, rawR);
            s_jpOut2.update(rawL, rawR);
            jp.setLevel(EmuJackPanel::AUDIO_OUT2, s_jpOut2.left(), s_jpOut2.right());
        }

        // IN1/IN2 levels → jack panel. Read polymorphically through the
        // platform accessor: on Linux with USE_VIRTUAL_AUDIO the live input
        // is a PulseMonitorCapture (not pcAudioIn*), and the panel VU bars
        // would otherwise stay flat even though the mixer sees the signal.
        if (auto* in0 = pc_platform_get_audio_input(0)) {
            int16_t rawL, rawR;
            in0->getInputLevel(rawL, rawR);
            s_jpIn1.update(rawL, rawR);
            jp.setLevel(EmuJackPanel::AUDIO_IN1, s_jpIn1.left(), s_jpIn1.right());
        }
        if (auto* in1 = pc_platform_get_audio_input(1)) {
            int16_t rawL, rawR;
            in1->getInputLevel(rawL, rawR);
            s_jpIn2.update(rawL, rawR);
            jp.setLevel(EmuJackPanel::AUDIO_IN2, s_jpIn2.left(), s_jpIn2.right());
        }

        audio_devices::checkHealth(audio_engine::module());
    }, 16, nullptr);
#endif

    // ── USB/UART periodic reconnect (5s) — auto-detect CrossPad by VID/PID ──
    lv_timer_create([](lv_timer_t*) {
        if (pc_platform_get_uart().isOpen()) return;          // already connected
        if (!pc_platform_get_usb_autoconnect()) return;

        auto crosspadPorts = PcUart::findPortsByVidPid(
            PcUart::CROSSPAD_VID, PcUart::CROSSPAD_PID);
        if (crosspadPorts.empty()) return;

        auto baud = static_cast<PcUart::BaudRate>(s_devicePrefs.uartBaud);
        for (auto& port : crosspadPorts) {
            if (pc_platform_get_uart().open(port, baud)) {
                showUsbJack();
                setDevicePrefs([&](DevicePreferences& p) { p.uartPort = port; });
                saveDevicePrefs();
                crosspad::addPlatformCapability(crosspad::Capability::Usb);
                printf("[USB] Auto-reconnected CrossPad on %s\n", port.c_str());
                break;
            }
        }
    }, 5000, nullptr);
}

} // namespace jack_wiring
