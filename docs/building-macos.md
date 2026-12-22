# The CrossPad simulator on macOS

For Apple silicon Macs. Intel Macs are not tried. To run CrossPad without
building it, take the DMG: [installing.md](installing.md).

## Once

```bash
xcode-select --install
brew install cmake ninja             # Homebrew: https://brew.sh
git clone --recursive https://github.com/CrossPad/crosspad-pc.git
cd crosspad-pc
```

## Build, run, test

```bash
cmake --preset macos-debug
cmake --build --preset macos-debug
bin/CrossPad
ctest --preset macos-debug
```

After `git pull`: `git submodule update --init --recursive`, then build.
`scripts/run.sh` builds when a source is newer than the binary, and runs.

The device window is 800x942 points and is drawn smaller, as a whole, where
the screen has less room.

## Permissions macOS asks for

Run from a terminal, the grant is the terminal's (System Settings -> Privacy &
Security).

- **Microphone**: the audio inputs. Refused, an input stays silent.
- **Bluetooth**: BLE MIDI, at start.
- **Input Monitoring / Accessibility**: not needed; the simulator reads keys
  only while its window is in front.

## Keys and pointer

As in [instructions.md](instructions.md), with these differences:

- `Cmd+Q` and `Cmd+W` quit.
- `F11`, `PageUp`, `PageDown` on a laptop keyboard: hold `fn` (`PageUp` /
  `PageDown` are `fn` + up / down arrow). `F11` alone is the system's "Show
  Desktop".
- Trackpad: two fingers scroll the encoder, a two-finger click is the power
  button. A trackpad has no middle click: use `Enter` for the encoder press.

## Audio and MIDI

CoreAudio and CoreMIDI devices show up in the jack panel (click a jack). A
CrossPad on USB connects by itself.

There are no virtual CrossPad sound devices on macOS (that needs a driver). To
record the simulator in a DAW, or feed it from one, install
[BlackHole](https://existential.audio/blackhole/)
(`brew install blackhole-2ch`, then reboot) and pick it in the jack panel: as an
OUT here and the DAW's input, or as an IN here and the DAW's output. Loopback
devices work the same way.

## Serial ports

The USB jack and the serial monitor app use `/dev/cu.usbmodem*`,
`cu.usbserial*`, `cu.wchusbserial*` and `cu.SLAB_USBtoUART*`. A port is opened
exclusively: close other serial monitors first.

## Not on macOS

Virtual audio devices, self-update (pull and build), GLOBAL keyboard capture.

## What is checked by whom

CI builds it, runs the tests and starts the packaged app headless on a hosted
macOS runner (arm64). One such runner has also run it with a real window, played
its synth into BlackHole and recorded it back, sent MIDI both ways over a virtual
port, restarted it with `F11`, quit it with `Cmd+Q` and `Cmd+W`, and run
`--lcd --hires` on a virtual 2x display (real pixels, clicks land). It has no USB
and no Bluetooth, and these are checked by hand on a Mac:

- [ ] Window draws, mouse and keys work, `Cmd+Q` and `Cmd+W` quit
- [ ] RST (bottom edge) restarts the simulator
- [ ] Audio out: play pads, hear it; change the output in the jack panel
- [ ] Audio in: pick the microphone, see the level
- [ ] MIDI with a real CrossPad, both directions (pads play; the DAW Control app
      sends what the pads send)
- [ ] USB serial: the serial monitor shows a CrossPad's log
- [ ] BLE MIDI: scan and connect
- [ ] Retina: the device window is sharp; `bin/CrossPad --lcd --hires` too, also
      after dragging its edge and `F11`
- [ ] Full screen: `bin/CrossPad --fullscreen`, `F11` back
- [ ] SD card: click the slot, pick a folder
- [ ] Sleep and wake while running: sound comes back
- [ ] Unplug the audio device and the CrossPad while running, plug them back
