# CrossPad PC

The [CrossPad](https://github.com/CrossPad) on your computer: the same crosspad-core, crosspad-gui (LVGL 9) and
apps as the ESP32-S3 firmware, with your sound cards and MIDI ports in its sockets. Use it to develop for the
CrossPad without one on the desk, or to play.

<p align="center">
  <img src="docs/images/device.png" height="420" alt="The device window: the CrossPad's front with cables in its sockets, the Sampler on its screen and a pad pressed">
  <img src="docs/images/hires.png" width="480" alt="The Sampler over a whole 1920x1080 monitor, drawn at its own resolution">
</p>

## Start

Installers for Windows, macOS and Linux: [docs/installing.md](docs/installing.md). From source:

```bash
# Ubuntu / Debian; other systems: see Documentation
sudo apt-get install -y build-essential cmake ninja-build git pkg-config libsdl2-dev libasound2-dev libpulse-dev libdbus-1-dev libpipewire-0.3-dev
git clone --recursive https://github.com/CrossPad/crosspad-pc.git && cd crosspad-pc
cmake --preset linux-debug && cmake --build --preset linux-debug
bin/CrossPad
```

| Command | What you get |
|---|---|
| `bin/CrossPad` | the device: pads, knob, power button, reset, a cable in every connected socket |
| `bin/CrossPad --lcd --hires` | the screen alone in a window of any size, drawn at the window's own pixels |
| `bin/CrossPad --fullscreen --hires` | the same over the whole monitor; F11 switches between the two |
| `bin/CrossPad --follow` | what the CrossPad on USB shows, live; with `--fullscreen` on the whole monitor |

| On the CrossPad | On the computer |
|---|---|
| Pads | mouse; keys `1234` / `QWER` / `ASDF` / `ZXCV` (on the device, switch the keyboard button on first) |
| Encoder | mouse wheel, middle button |
| Power button | right mouse button, Space or Ctrl: tap = back, hold = quick settings |
| Volume | U |
| Sockets, SD card | click one to pick the audio device, MIDI port, serial port or folder |

The view of a connected CrossPad opens from Settings > Window too, and from REPS on the CrossPad (SHOW ON PC). It
needs firmware v1.1.1 or newer; REPS itself is shown from its version 0.2.0.

## What works where

| | Linux | Windows | macOS |
|---|---|---|---|
| Apps, audio, MIDI | yes | yes | yes, checked in CI; [macOS notes](docs/building-macos.md) |
| Serial ports (USB-C socket, Serial app) | yes | yes | yes, not tried on a Mac yet |
| CrossPad as an audio device for other programs | yes (PipeWire, PulseAudio) | no | no |

## Documentation

- [PC simulator](https://crosspad.app/docs/start-here/pc-simulator/): build and run on Linux, macOS and Windows, and run the tests; [macOS notes](docs/building-macos.md)
- [Write your first app](https://crosspad.app/docs/how-to/new-app/) · [Platform parity](https://crosspad.app/docs/concepts/platform-parity/) · [Troubleshooting](https://crosspad.app/docs/troubleshooting/#simulator)
- [Virtual audio devices on Linux](docs/virtual-audio.md)
- [Runtime apps](docs/runtime-apps.md): write an app in Python, or C++, and install it into a running CrossPad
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
