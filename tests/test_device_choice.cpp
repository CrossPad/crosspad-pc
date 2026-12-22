// Which devices the simulator opens at the start: the MIDI port, and what
// device_preferences.json remembers.

#include <catch2/catch_test_macros.hpp>

#include "../src/DevicePrefs.hpp"
#include "../src/midi/PortChoice.hpp"

#include <filesystem>
#include <fstream>

using midi_devices::choosePort;

TEST_CASE("MIDI port: the saved one, a CrossPad, then the first that is no loop", "[midi]")
{
    const std::vector<std::string> ports = {"Midi Through:Midi Through Port-0 14:0", "Keys:Keys MIDI 1 24:0",
                                            "CrossPad:CrossPad MIDI 1 32:0"};
    CHECK(choosePort(ports, "") == 2);
    CHECK(choosePort(ports, "Keys:Keys MIDI 1 24:0") == 1);
    CHECK(choosePort(ports, "keys") == 1);
    CHECK(choosePort(ports, "Gone") == 2);
    CHECK(choosePort({ports[0], ports[1]}, "") == 1);
    CHECK(choosePort({ports[0]}, "") == -1);
    CHECK(choosePort({ports[0]}, ports[0]) == 0);   // asked for by name
    CHECK(choosePort({"Microsoft GS Wavetable Synth 0", "Keys 1"}, "") == 1);
    CHECK(choosePort({}, "Keys") == -1);
}

std::string pc_platform_resolve_profile_dir();   // test_runtime_apps.cpp's

TEST_CASE("Device preferences: every one comes back, under its key", "[settings]")
{
    const std::string dir = pc_platform_resolve_profile_dir();
    std::filesystem::create_directories(dir);
    {
        // As an older version wrote it: a key missing, one of the wrong type.
        std::ofstream(dir + "/device_preferences.json")
            << R"({"audio_out1":"A","audio_out2_pa":"b","audio_in2":"C","uart_baud":9600,"ble_mode":"x","fullscreen_4x3":true})";
    }
    s_devicePrefs = {};
    loadDevicePrefs();
    CHECK(s_devicePrefs.audioOut[0] == "A");
    CHECK(s_devicePrefs.audioOutSink[1] == "b");
    CHECK(s_devicePrefs.audioIn[1] == "C");
    CHECK(s_devicePrefs.uartBaud == 9600);
    CHECK(s_devicePrefs.bleMode == 0);
    CHECK(s_devicePrefs.fullscreen4x3);

    setDevicePrefs([](DevicePreferences& p) { p.midiIn = "in \"quoted\""; });
    saveDevicePrefs();
    s_devicePrefs = {};
    loadDevicePrefs();
    CHECK(s_devicePrefs.audioOut[0] == "A");
    CHECK(s_devicePrefs.midiIn == "in \"quoted\"");
    CHECK(s_devicePrefs.uartBaud == 9600);
    std::filesystem::remove(dir + "/device_preferences.json");
}
