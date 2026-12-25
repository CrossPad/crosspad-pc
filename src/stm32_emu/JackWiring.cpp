/**
 * @file JackWiring.cpp
 * @brief See JackWiring.hpp.
 */

#include "JackWiring.hpp"

#include "DevicePrefs.hpp"
#include "crosspad_app.hpp"
#include "pc_stubs/GuiThread.hpp"
#include "pc_stubs/pc_platform.h"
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
#include "crosspad/synth/IAudioInput.hpp"

#include <cstdlib>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

using Jack = EmuJackPanel;

static EmuJackPanel* s_panel = nullptr;

/* A socket's cable, name and list, from what the list offers ("(None)" first)
 * and the name of what is open ("" = nothing). */
static void show(Jack::JackId id, const std::vector<std::string>& names, const std::string& open, bool connected)
{
    const auto at = std::find(names.begin(), names.end(), open);
    s_panel->setDeviceName(id, open);
    s_panel->setConnected(id, connected);
    s_panel->setDeviceList(id, names, at == names.end() ? 0 : (int)(at - names.begin()));
}

/* ── Audio and MIDI ───────────────────────────────────────────────────── */

/* What the lists offer, LVGL thread. Listing blocks, so it runs beside: the
 * lists open with the last answer and change when the new one is in. */
#ifdef USE_AUDIO
static audio_devices::Lists s_audio{{"(None)"}, {"(None)"}};

static Jack::JackId audioJack(bool isOut, int slot)
{
    return static_cast<Jack::JackId>((isOut ? Jack::AUDIO_OUT1 : Jack::AUDIO_IN1) + slot);
}

static void showAudio(bool isOut, int slot, const audio_devices::SlotView& now)
{
    show(audioJack(isOut, slot), isOut ? s_audio.out : s_audio.in, now.label, now.connected);
}
#endif
#ifdef USE_MIDI
static std::vector<std::string> s_midi[2] = {{"(None)"}, {"(None)"}};   // [isOut]

static void showMidi()
{
    for (const bool isOut : {true, false}) {
        const std::string open = midi_devices::openPort(isOut);
        show(isOut ? Jack::MIDI_OUT : Jack::MIDI_IN, s_midi[isOut], open, !open.empty());
    }
}
#endif

static std::atomic<bool> s_listing{false};

static void listDevices()
{
    if (s_listing.exchange(true)) return;
    pc_gui::background([] {
#ifdef USE_AUDIO
        auto audio = audio_devices::list();
        std::vector<audio_devices::SlotView> now;
        for (const bool isOut : {true, false})
            for (int slot = 0; slot < audio_devices::kSlots; ++slot) now.push_back(audio_devices::view(isOut, slot));
        pc_gui::post([audio, now] {
            s_audio = audio;
            for (size_t i = 0; i < now.size(); ++i)
                showAudio(i < audio_devices::kSlots, (int)i % audio_devices::kSlots, now[i]);
        });
#endif
#ifdef USE_MIDI
        std::vector<std::string> ports[2] = {midi_devices::list(false), midi_devices::list(true)};
        pc_gui::post([in = ports[0], out = ports[1]] {
            s_midi[false] = in;
            s_midi[true]  = out;
            for (auto& names : s_midi) names.insert(names.begin(), "(None)");
            showMidi();
        });
#endif
        s_listing = false;
    });
}

/* ── USB: the serial port ─────────────────────────────────────────────── */

static std::vector<std::string> s_usbPorts;   ///< as the list shows them

/// Each port by the name its device gives, the port beside it.
static void showUsb()
{
    PcUart& uart = pc_platform_get_uart();
    const std::string open = uart.isOpen() ? uart.getPortName() : std::string{};
    auto nameOf = [](const std::string& port) {
        std::string name = PcUart::describePort(port);
        return name.empty() ? port : name;
    };
    s_usbPorts = PcUart::enumeratePorts();
    std::vector<std::string> names{"(None)"}, details{""};
    int current = 0;
    for (const auto& port : s_usbPorts) {
        names.push_back(nameOf(port));
        details.push_back(names.back() == port ? std::string{} : port.substr(port.find_last_of('/') + 1));
        if (port == open) current = static_cast<int>(names.size()) - 1;
    }
    s_panel->setDeviceList(Jack::USB, names, current, details);
    s_panel->setDeviceName(Jack::USB, open.empty() ? open : nameOf(open));
    s_panel->setConnected(Jack::USB, !open.empty());
}

static bool openUsb(const std::string& port)
{
    if (!pc_platform_get_uart().open(port, static_cast<PcUart::BaudRate>(s_devicePrefs.uartBaud))) return false;
    crosspad::addPlatformCapability(crosspad::Capability::Usb);
    if (s_devicePrefs.uartPort != port) {
        setDevicePrefs([&](DevicePreferences& p) { p.uartPort = port; });
        saveDevicePrefs();
    }
    return true;
}

/// A CrossPad by its VID and PID, when nothing is open and Settings allows it.
/// Not in a test instance: the CrossPad on this computer is somebody's.
static bool findUsb()
{
    static const bool s_leaveBoards = std::getenv("CROSSPAD_NO_MIDI") != nullptr;
    if (s_leaveBoards) return false;
    if (pc_platform_get_uart().isOpen() || !pc_platform_get_usb_autoconnect()) return false;
    for (const auto& port : PcUart::findPortsByVidPid(PcUart::CROSSPAD_VID, PcUart::CROSSPAD_PID)) {
        if (!openUsb(port)) continue;
        printf("[USB] Auto-connected CrossPad on %s\n", port.c_str());
        return true;
    }
    return false;
}

static void pickUsb(unsigned int index)
{
    pc_platform_get_uart().close();
    if (index == 0 || index > s_usbPorts.size()) {
        printf("[JackPanel] USB/UART disconnected\n");
        crosspad::removePlatformCapability(crosspad::Capability::Usb);
        setDevicePrefs([](DevicePreferences& p) { p.uartPort.clear(); });
        saveDevicePrefs();
    } else {
        openUsb(s_usbPorts[index - 1]);
    }
    showUsb();
}

/* ── Picks ────────────────────────────────────────────────────────────── */

/// @p names[@p index], "" for "(None)" and past the end.
[[maybe_unused]] static std::string nameAt(const std::vector<std::string>& names, unsigned int index)
{
    return index > 0 && index < names.size() ? names[index] : std::string{};
}

/* Opening a device blocks for 100-500 ms, so beside the LVGL thread. The pick
 * is the name shown at that position: positions move when a list changes. */
static void onPicked(int jack, unsigned int index)
{
    switch (jack) {
#ifdef USE_AUDIO
        case Jack::AUDIO_OUT1:
        case Jack::AUDIO_OUT2:
        case Jack::AUDIO_IN1:
        case Jack::AUDIO_IN2: {
            const bool isOut = jack <= Jack::AUDIO_OUT2;
            const int slot = jack - (isOut ? Jack::AUDIO_OUT1 : Jack::AUDIO_IN1);
            pc_gui::background([isOut, slot, name = nameAt(isOut ? s_audio.out : s_audio.in, index)] {
                std::string shown;
                audio_devices::pick(isOut, slot, name, shown);
            });
            break;
        }
#endif
#ifdef USE_MIDI
        case Jack::MIDI_OUT:
        case Jack::MIDI_IN: {
            const bool isOut = jack == Jack::MIDI_OUT;
            pc_gui::background([isOut, name = nameAt(s_midi[isOut], index)] {
                midi_devices::pick(isOut, name);
                pc_gui::post(showMidi);
            });
            break;
        }
#endif
        case Jack::USB: pickUsb(index); break;
        default: break;
    }
}

/* ── Meters ───────────────────────────────────────────────────────────── */

#ifdef USE_AUDIO
static void meter(lv_timer_t*)
{
    static crosspad::PeakMeter s_main(238);   // the top bar's, slower to fall
    static crosspad::PeakMeter s_jack[4] = {crosspad::PeakMeter(230), crosspad::PeakMeter(230),
                                            crosspad::PeakMeter(230), crosspad::PeakMeter(230)};
    for (int jack = Jack::AUDIO_OUT1; jack <= Jack::AUDIO_IN2; ++jack) {
        int16_t l = 0, r = 0;
        if (jack < Jack::AUDIO_IN1) audio_devices::output(jack).getOutputLevel(l, r);
        else if (auto* in = pc_platform_get_audio_input(jack - Jack::AUDIO_IN1)) in->getInputLevel(l, r);
        s_jack[jack].update(l, r);
        s_panel->setLevel(static_cast<Jack::JackId>(jack), s_jack[jack].left(), s_jack[jack].right());
        if (jack != Jack::AUDIO_OUT1) continue;
        s_main.update(l, r);
        crosspad_gui::vu_set_levels(s_main.left(), s_main.right());
    }
}
#endif

void jack_wiring::start(EmuJackPanel& panel)
{
    s_panel = &panel;
#ifdef USE_AUDIO
    audio_devices::setOnSlotChanged([](bool isOut, int slot, const audio_devices::SlotView& now) {
        pc_gui::post([=] { showAudio(isOut, slot, now); });
    });
    for (const bool isOut : {true, false})
        for (int slot = 0; slot < audio_devices::kSlots; ++slot)
            showAudio(isOut, slot, audio_devices::view(isOut, slot));
    lv_timer_create(meter, 16, nullptr);
    lv_timer_create([](lv_timer_t*) { audio_devices::checkHealth(audio_engine::module()); }, 5000, nullptr);
#endif
#ifdef USE_MIDI
    showMidi();
    midi_devices::startWatch(showMidi);
#endif
    listDevices();

    if (s_devicePrefs.uartPort.empty() || !openUsb(s_devicePrefs.uartPort)) findUsb();
    showUsb();
    lv_timer_create([](lv_timer_t*) { if (findUsb()) showUsb(); }, 5000, nullptr);

    // Devices come and go: listed anew each time a list opens.
    panel.setOnListOpening([](int jack) { jack == Jack::USB ? showUsb() : listDevices(); });
    panel.setOnDeviceSelected(onPicked);
}
