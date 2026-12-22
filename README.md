# CrossPad PC

Desktop simulator for the [CrossPad](https://github.com/CrossPad) 16-pad MIDI controller: the same crosspad-core,
crosspad-gui (LVGL 9) and apps as the ESP32-S3 firmware, in an SDL2 window that draws the LCD, pads, encoder
and power button. It runs on Linux, Windows and macOS. Serial ports (the virtual USB/UART link, the serial
monitor app) work on Windows and Linux; on macOS they are missing, and MIDI and audio are not well tested.

## Quickstart (Ubuntu / Debian)

```bash
sudo apt-get update && sudo apt-get install -y build-essential cmake ninja-build git pkg-config libsdl2-dev libasound2-dev libpulse-dev libdbus-1-dev
git clone --recursive https://github.com/CrossPad/crosspad-pc.git ~/crosspad-pc
cd ~/crosspad-pc
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug && cmake --build build
./bin/CrossPad
```

## Your CrossPad on the big screen

`./bin/CrossPad --follow` shows live what the CrossPad on USB shows, in a window or (`--fullscreen`) on the whole
monitor. In the simulator: Settings -> Window -> *Show the connected CrossPad*. REPS on the CrossPad has SHOW ON PC.
It needs firmware v1.1.1 or newer, for REPS its version 0.2.0.

## Documentation

- [PC simulator](https://crosspad.app/docs/start-here/pc-simulator/): build and run on Linux, macOS and Windows (Visual Studio 2022 + vcpkg), and run the tests
- [Troubleshooting → Simulator](https://crosspad.app/docs/troubleshooting/#simulator) · [Platform parity](https://crosspad.app/docs/concepts/platform-parity/) · [Write your first app](https://crosspad.app/docs/how-to/new-app/)
- [CLAUDE.md](CLAUDE.md): contributor notes (CMake options, architecture, app manager, remote-control port)

## License

GPL-3.0-or-later, see [LICENSE](LICENSE). Code from LVGL's `lv_port_pc_vscode` template is MIT
([LICENSES/MIT-lv_port_pc_vscode.txt](LICENSES/MIT-lv_port_pc_vscode.txt)); `lib/ml_synth/`
(ML_SynthTools, Marcel Licence) is GPL-3.0-or-later. Submodules (LVGL, FreeRTOS, crosspad-core,
crosspad-gui, the apps) and the libraries CMake fetches (RtMidi, RtAudio, ArduinoJson, SimpleBLE, fmt,
Catch2) keep their own licenses; SimpleBLE is GPL-3.0, with a commercial license sold by its authors.

### No warranty, intended use

CrossPad is a musical instrument. This software is provided "as is", without
warranty of any kind (GPL-3.0 sections 15 and 16). It is not designed, tested
or certified for safety-critical use — medical, military, aviation,
automotive, nuclear or life-support systems — and should not be relied on
where a failure could cause injury, death or damage to property. Details:
[Legal](https://crosspad.app/docs/reference/legal/).
