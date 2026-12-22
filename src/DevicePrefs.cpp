/**
 * @file DevicePrefs.cpp
 * @brief See DevicePrefs.hpp.
 */

#include "DevicePrefs.hpp"

#include "pc_stubs/pc_platform.h"

#include <ArduinoJson.h>

#include <cstdio>
#include <filesystem>
#include <fstream>

DevicePreferences s_devicePrefs;
std::recursive_mutex s_prefsMutex;

/// Every preference with its key in the file.
template <typename F>
static void eachPref(DevicePreferences& p, F&& f)
{
    f("audio_out1", p.audioOut[0]);
    f("audio_out2", p.audioOut[1]);
    f("audio_out1_pa", p.audioOutSink[0]);
    f("audio_out2_pa", p.audioOutSink[1]);
    f("audio_in1", p.audioIn[0]);
    f("audio_in2", p.audioIn[1]);
    f("midi_out", p.midiOut);
    f("midi_in", p.midiIn);
    f("sdcard_path", p.sdcardPath);
    f("uart_port", p.uartPort);
    f("uart_baud", p.uartBaud);
    f("ble_device", p.bleDevice);
    f("ble_mode", p.bleMode);
    f("pw_takeover_default", p.pwTakeoverDefault);
    f("fullscreen_4x3", p.fullscreen4x3);
    f("fullscreen_hint_shown", p.fullscreenHintShown);
    f("pw_prev_default_sink", p.pwPrevDefaultSink);
}

/* Resolved, not the store's: the fullscreen's 4:3 is read before the store is
 * set up (crosspad_app_fullscreen_4x3()). The same directory. */
static std::string prefsPath()
{
    return pc_platform_resolve_profile_dir() + "/device_preferences.json";
}

DevicePreferences devicePrefs()
{
    std::lock_guard<std::recursive_mutex> lock(s_prefsMutex);
    return s_devicePrefs;
}

void loadDevicePrefs()
{
    const std::string path = prefsPath();
    std::ifstream f(path);
    if (!f.is_open()) {
        printf("[DevPrefs] No saved preferences at %s\n", path.c_str());
        return;
    }
    JsonDocument doc;
    if (DeserializationError err = deserializeJson(doc, f)) {
        printf("[DevPrefs] Parse error: %s\n", err.c_str());
        return;
    }
    setDevicePrefs([&](DevicePreferences& p) {
        eachPref(p, [&](const char* key, auto& value) {
            using T = std::remove_reference_t<decltype(value)>;
            if (doc[key].is<T>()) value = doc[key].as<T>();
        });
        printf("[DevPrefs] Loaded: out1='%s' out2='%s' in1='%s' in2='%s' midiOut='%s' midiIn='%s' sd='%s' uart='%s@%u'\n",
               p.audioOut[0].c_str(), p.audioOut[1].c_str(), p.audioIn[0].c_str(), p.audioIn[1].c_str(),
               p.midiOut.c_str(), p.midiIn.c_str(), p.sdcardPath.c_str(), p.uartPort.c_str(), p.uartBaud);
    });
}

void saveDevicePrefs()
{
    std::lock_guard<std::recursive_mutex> lock(s_prefsMutex);
    JsonDocument doc;
    eachPref(s_devicePrefs, [&](const char* key, const auto& value) { doc[key] = value; });

    // Beside it, then over it: a process killed mid-write leaves the old file.
    const std::string path = prefsPath(), tmp = path + ".tmp";
    {
        std::ofstream f(tmp);
        if (f.is_open()) serializeJsonPretty(doc, f);
        if (!f.flush()) {
            printf("[DevPrefs] Failed to write %s\n", tmp.c_str());
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) printf("[DevPrefs] Failed to replace %s: %s\n", path.c_str(), ec.message().c_str());
    else    printf("[DevPrefs] Saved to %s\n", path.c_str());
}
