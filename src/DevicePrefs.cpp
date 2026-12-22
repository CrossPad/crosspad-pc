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

static std::string getDevicePrefsPath() {
    /* Resolved, not the store's: the fullscreen's 4:3 is read before the
     * store is set up (crosspad_app_fullscreen_4x3()). The same directory. */
    return pc_platform_resolve_profile_dir() + "/device_preferences.json";
}

void loadDevicePrefs() {
    std::string path = getDevicePrefsPath();
    std::ifstream f(path);
    if (!f.is_open()) {
        printf("[DevPrefs] No saved preferences at %s\n", path.c_str());
        return;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    if (err) {
        printf("[DevPrefs] Parse error: %s\n", err.c_str());
        return;
    }

    if (doc["audio_out1"].is<const char*>()) s_devicePrefs.audioOut1 = doc["audio_out1"].as<const char*>();
    if (doc["audio_out2"].is<const char*>()) s_devicePrefs.audioOut2 = doc["audio_out2"].as<const char*>();
    if (doc["audio_out1_pa"].is<const char*>()) s_devicePrefs.audioOut1Pa = doc["audio_out1_pa"].as<const char*>();
    if (doc["audio_out2_pa"].is<const char*>()) s_devicePrefs.audioOut2Pa = doc["audio_out2_pa"].as<const char*>();
    if (doc["audio_in1"].is<const char*>())  s_devicePrefs.audioIn1  = doc["audio_in1"].as<const char*>();
    if (doc["audio_in2"].is<const char*>())  s_devicePrefs.audioIn2  = doc["audio_in2"].as<const char*>();
    if (doc["midi_out"].is<const char*>())   s_devicePrefs.midiOut   = doc["midi_out"].as<const char*>();
    if (doc["midi_in"].is<const char*>())    s_devicePrefs.midiIn    = doc["midi_in"].as<const char*>();
    if (doc["sdcard_path"].is<const char*>()) s_devicePrefs.sdcardPath = doc["sdcard_path"].as<const char*>();
    if (doc["uart_port"].is<const char*>())  s_devicePrefs.uartPort   = doc["uart_port"].as<const char*>();
    if (doc["uart_baud"].is<uint32_t>())     s_devicePrefs.uartBaud   = doc["uart_baud"].as<uint32_t>();
    if (doc["ble_device"].is<const char*>()) s_devicePrefs.bleDevice  = doc["ble_device"].as<const char*>();
    if (doc["ble_mode"].is<uint8_t>())       s_devicePrefs.bleMode    = doc["ble_mode"].as<uint8_t>();
    if (doc["pw_takeover_default"].is<bool>()) s_devicePrefs.pwTakeoverDefault = doc["pw_takeover_default"].as<bool>();
    if (doc["fullscreen_4x3"].is<bool>()) s_devicePrefs.fullscreen4x3 = doc["fullscreen_4x3"].as<bool>();
    if (doc["fullscreen_hint_shown"].is<bool>()) s_devicePrefs.fullscreenHintShown = doc["fullscreen_hint_shown"].as<bool>();
    if (doc["pw_prev_default_sink"].is<const char*>()) s_devicePrefs.pwPrevDefaultSink = doc["pw_prev_default_sink"].as<const char*>();

    printf("[DevPrefs] Loaded: out1='%s' out2='%s' in1='%s' in2='%s' midiOut='%s' midiIn='%s' sd='%s' uart='%s@%u'\n",
           s_devicePrefs.audioOut1.c_str(), s_devicePrefs.audioOut2.c_str(),
           s_devicePrefs.audioIn1.c_str(), s_devicePrefs.audioIn2.c_str(),
           s_devicePrefs.midiOut.c_str(), s_devicePrefs.midiIn.c_str(),
           s_devicePrefs.sdcardPath.c_str(),
           s_devicePrefs.uartPort.c_str(), s_devicePrefs.uartBaud);
}

void saveDevicePrefs() {
    std::lock_guard<std::recursive_mutex> lock(s_prefsMutex);
    std::string path = getDevicePrefsPath();
    JsonDocument doc;
    doc["audio_out1"] = s_devicePrefs.audioOut1;
    doc["audio_out2"] = s_devicePrefs.audioOut2;
    doc["audio_out1_pa"] = s_devicePrefs.audioOut1Pa;
    doc["audio_out2_pa"] = s_devicePrefs.audioOut2Pa;
    doc["audio_in1"]  = s_devicePrefs.audioIn1;
    doc["audio_in2"]  = s_devicePrefs.audioIn2;
    doc["midi_out"]    = s_devicePrefs.midiOut;
    doc["midi_in"]     = s_devicePrefs.midiIn;
    doc["sdcard_path"] = s_devicePrefs.sdcardPath;
    doc["uart_port"]   = s_devicePrefs.uartPort;
    doc["uart_baud"]   = s_devicePrefs.uartBaud;
    doc["ble_device"]  = s_devicePrefs.bleDevice;
    doc["ble_mode"]    = s_devicePrefs.bleMode;
    doc["pw_takeover_default"]  = s_devicePrefs.pwTakeoverDefault;
    doc["fullscreen_4x3"]       = s_devicePrefs.fullscreen4x3;
    doc["fullscreen_hint_shown"] = s_devicePrefs.fullscreenHintShown;
    doc["pw_prev_default_sink"] = s_devicePrefs.pwPrevDefaultSink;

    // Beside it, then over it: a process killed mid-write leaves the old file.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp);
        if (!f.is_open()) {
            printf("[DevPrefs] Failed to write %s\n", tmp.c_str());
            return;
        }
        serializeJsonPretty(doc, f);
        if (!f.flush()) {
            printf("[DevPrefs] Failed to write %s\n", tmp.c_str());
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        printf("[DevPrefs] Failed to replace %s: %s\n", path.c_str(), ec.message().c_str());
        return;
    }
    printf("[DevPrefs] Saved to %s\n", path.c_str());
}
