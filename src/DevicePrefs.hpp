/**
 * @file DevicePrefs.hpp
 * @brief The computer's own settings: devices, ports, the card, the window
 *        (device_preferences.json in the profile directory).
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

struct DevicePreferences {
    std::string audioOut1;
    std::string audioOut2;
    // Technical PA sink name when OUT was routed via `pactl move-sink-input`
    // to a PulseAudio-only sink (e.g. motherboard analog not exposed by ALSA).
    // Empty if OUT is bound directly via RtAudio. Persisted across restarts so
    // the "Family 17h Pro" / "Rembrandt HDMI" pick is restored on next launch.
    std::string audioOut1Pa;
    std::string audioOut2Pa;
    std::string audioIn1;
    std::string audioIn2;
    std::string midiOut;
    std::string midiIn;
    std::string sdcardPath;
    std::string uartPort;
    uint32_t    uartBaud = 115200;
    std::string bleDevice;    // Last connected BLE MIDI device address
    uint8_t     bleMode = 0;  // 0=Host, 1=Server
    // Native PipeWire: make CrossPad IN 1/2 the system default sink while active.
    // Opt-in: every other program's sound then goes into the mixer's Input 1,
    // which a fresh mixer does not route to any output, so a new user would
    // hear their desktop go quiet the moment the simulator starts.
    bool        pwTakeoverDefault = false;
    // --fullscreen at the board's 320x240 instead of 16:9.
    bool        fullscreen4x3 = false;
    // The keys that leave the full screen have been shown (once is enough).
    bool        fullscreenHintShown = false;
    // Sink name to restore on shutdown. Non-empty at startup means the previous
    // run died before restoring — used for crash recovery, not the live default.
    std::string pwPrevDefaultSink;
};

extern DevicePreferences s_devicePrefs;
/* The preferences are written from the LVGL thread (jack panel, SD slot,
 * BLE), the audio-device workers and the control port's thread (device
 * picks), the boot worker and the shutdown. Every write and every save
 * holds this; a save that read a string another thread was assigning, or
 * two saves writing the file at once, was a crash or a torn JSON that
 * dropped every preference at the next start. */
extern std::recursive_mutex s_prefsMutex;

/// Change the preferences in memory, from any thread; saveDevicePrefs()
/// writes them out.
template <typename F>
void setDevicePrefs(F&& change) {
    std::lock_guard<std::recursive_mutex> lock(s_prefsMutex);
    change(s_devicePrefs);
}

void loadDevicePrefs();
void saveDevicePrefs();
