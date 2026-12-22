/**
 * @file MidiDevices.cpp
 * @brief See MidiDevices.hpp.
 */

#include "MidiDevices.hpp"

#include "DevicePrefs.hpp"
#include "midi/PcMidi.hpp"
#include "midi/PortChoice.hpp"
#include "pc_stubs/GuiThread.hpp"
#ifndef __EMSCRIPTEN__
#include "twin/Follow.hpp"
#endif
#ifdef USE_BLE
#include "apps/settings/settings_app.h"
#include "midi/PcBleMidi.hpp"
#endif

#include "crosspad-gui/twin/app_feed.h"
#include "crosspad/midi/MidiInputHandler.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/protocol/Stm32MessageHandler.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad/status/CrosspadStatus.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>

#ifdef USE_BLE
PcBleMidi bleMidi;   // Settings talks to it too
#endif

namespace midi_devices {

static PcMidi            s_usb;
static Controls          s_controls;
static std::mutex        s_lock;             ///< which ports to open, and opening them
static bool              s_unplugged[2];     ///< [isOut] "nothing" was picked in this run
static std::atomic<bool> s_looking{false};
static std::atomic<bool> s_hearsCrossPad{false};   ///< the open input is a CrossPad's

/* RtMidi and SimpleBLE call from threads of their own; the pads, their LEDs
 * and the event bus (a FreeRTOS queue) belong to the LVGL thread. */
static void play(const char* from, uint8_t channel, uint8_t note, uint8_t velocity)
{
    printf("[%s IN] Note%s ch=%u note=%u vel=%u\n", from, velocity ? "On " : "Off", channel + 1, note, velocity);
    pc_gui::post([=] {
        auto& pads = crosspad::getPadManager();
        const uint8_t pad = pads.getPadForMidiNote(note);
        if (pad < 16) {
            if (velocity) pads.handlePadPress(pad, velocity);
            else          pads.handlePadRelease(pad);
        } else {
            if (velocity) pads.handleMidiNoteOn(channel, note, velocity);
            else          pads.handleMidiNoteOff(channel, note);
        }
    });
}

/// Look what ports there are and open the right ones; true when that changed
/// which are open.
static bool update()
{
    std::lock_guard<std::mutex> lk(s_lock);
    const DevicePreferences prefs = devicePrefs();
    const auto outs = PcMidi::ports(true), ins = PcMidi::ports(false);
    int out = s_unplugged[true] ? -1 : choosePort(outs, prefs.midiOut);
    int in  = s_unplugged[false] ? -1 : choosePort(ins, prefs.midiIn);
#ifndef __EMSCRIPTEN__
    // On Windows a view of the CrossPad gets its port for as long as it is open.
    if (twin_view::needsMidiPort()) {
        if (out >= 0 && sharesName(outs[out], "CrossPad")) out = -1;
        if (in >= 0 && sharesName(ins[in], "CrossPad")) in = -1;
    }
#endif
    if (s_usb.portName(true) == (out < 0 ? std::string{} : outs[out]) &&
        s_usb.portName(false) == (in < 0 ? std::string{} : ins[in])) return false;
    s_usb.begin(out, in);
    s_hearsCrossPad = sharesName(s_usb.portName(false), "CrossPad");
    return true;
}

void open(const Controls& controls)
{
    s_controls = controls;
    // The handlers before the ports: RtMidi calls from the first message on.
    s_usb.setHandleNoteOn([](uint8_t ch, uint8_t n, uint8_t vel) { play("MIDI", ch, n, vel); });
    s_usb.setHandleNoteOff([](uint8_t ch, uint8_t n, uint8_t) { play("MIDI", ch, n, 0); });
    s_usb.setHandleControlChange([](uint8_t channel, uint8_t cc, uint8_t value) {
        printf("[MIDI IN] CC      ch=%u cc=%u  val=%u\n", channel + 1, cc, value);
        if (channel != 0 || (cc != 1 && cc != 64)) return;
        pc_gui::post([=] {
            if (cc == 1) s_controls.encoderTurned(value);
            else         s_controls.encoderPressed(value >= 64);
        });
    });
    s_usb.setHandleSystemExclusive([](uint8_t* data, unsigned size) {
        pc_gui::post([frame = std::vector<uint8_t>(data, data + size)]() mutable {
#ifndef __EMSCRIPTEN__
            // Not from any other instrument that happens to be on the input.
            if (s_hearsCrossPad) twin_view::request(frame.data(), frame.size());
#endif
            s_controls.sysEx->handleMessage(frame.data(), (unsigned)frame.size());
        });
    });
    update();
}

crosspad::IMidiOutput& usbOut() { return s_usb; }

void startWatch(void (*changed)())
{
    static void (*s_changed)();
    s_changed = changed;
    lv_timer_create([](lv_timer_t*) {
        if (s_looking.exchange(true)) return;
        pc_gui::background([] {
            if (update()) pc_gui::post([] { s_changed(); });
            s_looking = false;
        });
    }, 3000, nullptr);
}

std::string openPort(bool isOut) { return s_usb.portName(isOut); }

std::vector<std::string> list(bool isOut) { return PcMidi::ports(isOut); }

void pick(bool isOut, const std::string& port)
{
    {
        std::lock_guard<std::mutex> lk(s_lock);
        s_unplugged[isOut] = port.empty();
    }
    setDevicePrefs([&](DevicePreferences& p) { (isOut ? p.midiOut : p.midiIn) = port; });
    saveDevicePrefs();
    update();
}

#ifdef USE_BLE
void openBle(crosspad::MidiInputHandler& router)
{
    auto& wireless = crosspad::CrosspadSettings::getInstance()->wireless;
    const uint8_t saved = devicePrefs().bleMode;
    if (saved <= 1) wireless.bleMidiMode = saved;
    bleMidi.setNoteOffset(wireless.bleMidiNoteOffset);
    // What it hears of its own is filtered by PcBleMidi already.
    bleMidi.setHandleNoteOn([](uint8_t ch, uint8_t n, uint8_t vel) {
        ble_settings_log_midi_in(0x90 | ch, n, vel);
        play("BLE", ch, n, vel);
    });
    bleMidi.setHandleNoteOff([](uint8_t ch, uint8_t n, uint8_t vel) {
        ble_settings_log_midi_in(0x80 | ch, n, vel);
        play("BLE", ch, n, 0);
    });
    bleMidi.setHandleControlChange([](uint8_t ch, uint8_t cc, uint8_t value) {
        printf("[BLE IN] CC      ch=%u cc=%u  val=%u\n", ch + 1, cc, value);
        ble_settings_log_midi_in(0xB0 | ch, cc, value);
    });
    if (!crosspad_gui::app_feed::following())   // a view opens no radio
        bleMidi.begin(wireless.bleMidiMode == 0 ? crosspad::BleMidiMode::Host : crosspad::BleMidiMode::Server);
    bleMidi.setOnConnectionChanged([](bool connected, const crosspad::BleMidiDevice& dev) {
        printf("[BLE MIDI] %s: %s (%s)\n", connected ? "Connected" : "Disconnected", dev.name.c_str(),
               dev.address.c_str());
        pc_gui::post([connected, address = dev.address] {
            if (auto* st = crosspad::getPlatformServices().status) st->bluetoothConnected = connected;
            if (!connected) return;
            setDevicePrefs([&](DevicePreferences& p) { p.bleDevice = address; });
            saveDevicePrefs();
        });
    });
    crosspad::getPlatformServices().setBleMidi(&bleMidi);
    router.setBleOutput(&bleMidi);   // the pads' notes
}
#endif

} // namespace midi_devices
