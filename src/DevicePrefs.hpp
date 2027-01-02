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
    /// OUT 1/2 and OUT 3/4: the name on the list, and the sound server's sink
    /// when the pick is one ("" = an RtAudio device by that name).
    std::string audioOut[2], audioOutSink[2];
    std::string audioIn[2];
    std::string midiOut, midiIn;
    std::string sdcardPath;
    std::string uartPort;
    uint32_t    uartBaud = 115200;
    std::string bleDevice;    ///< last connected BLE MIDI device's address
    uint8_t     bleMode = 0;  ///< 0 = host, 1 = server
    /// PipeWire: make CrossPad IN 1/2 the system's default sink while running.
    /// Opt-in: every other program's sound then goes into the mixer's Input 1,
    /// which a fresh mixer does not route to any output, so a new user would
    /// hear their desktop go quiet the moment the simulator starts.
    bool        pwTakeoverDefault = false;
    /// The default sink before the takeover, to restore. Not empty at the
    /// start: the run before died without restoring it.
    std::string pwPrevDefaultSink;
    bool        fullscreen4x3 = false;        ///< --fullscreen at 320x240 instead of 16:9
    bool        hiresBoard = false;           ///< --hires laid out as the board's 320x240, scaled
    bool        followScreenOnly = false;     ///< a view of a CrossPad shows its screen, not all of it
    bool        fullscreenHintShown = false;  ///< the keys that leave the full screen have been shown
};

/* Written from the LVGL thread, the audio-device workers, the control port's
 * thread, the boot worker and the shutdown: every write and every save holds
 * the lock. */
extern DevicePreferences s_devicePrefs;
extern std::recursive_mutex s_prefsMutex;

/// Change the preferences in memory, from any thread; saveDevicePrefs()
/// writes them out.
template <typename F>
void setDevicePrefs(F&& change)
{
    std::lock_guard<std::recursive_mutex> lock(s_prefsMutex);
    change(s_devicePrefs);
}

DevicePreferences devicePrefs();   ///< a copy, from any thread
void loadDevicePrefs();
void saveDevicePrefs();
