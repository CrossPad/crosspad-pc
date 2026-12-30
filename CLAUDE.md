# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Default Tools

**Prefer the CrossPad MCP tools** over raw shell for building, running, testing and driving the simulator. They live in the separate [crosspad-mcp](https://github.com/CrossPad/crosspad-mcp) repo (it used to sit here under `tools/mcp-server/`); its `crosspad` skill maps the tool set, and https://crosspad.app/docs/reference/mcp-tools/ lists every tool. The tools resolve this repo through `CROSSPAD_PC_ROOT`. Build, repo and code-search tools work without a running simulator; the `[PC sim]` tools talk to it over the TCP control port (§ Remote Control Server).

## Project Overview

CrossPad PC — a desktop simulator for the CrossPad embedded device. Runs the same LVGL GUI + crosspad-core/crosspad-gui libraries on desktop via SDL2, with MIDI I/O (RtMidi), BLE MIDI (SimpleBLE), audio in/out (RtAudio; PipeWire virtual sinks on Linux, see `docs/virtual-audio.md`), and an STM32 hardware emulator window (4x4 pad grid, rotary encoder, power button). Used for rapid development before deploying to the ESP32-S3 board (firmware: [platform-idf](https://github.com/CrossPad/platform-idf)). What differs from the board: [Platform parity](https://crosspad.app/docs/concepts/platform-parity/).

## Docs

Setup, build, run and tests for Linux, macOS and Windows are on the site, not here:

- https://crosspad.app/docs/start-here/pc-simulator/ — deps, clone, build, run, tests
- https://crosspad.app/docs/troubleshooting/#simulator — SDL2/ALSA/DBus not found, no window, port 19840 taken
- https://crosspad.app/docs/how-to/new-app/ — writing an app (the "No board? Use the PC simulator" aside covers `scripts/app_manager.py new`)
- https://crosspad.app/docs/concepts/architecture/, https://crosspad.app/docs/concepts/where-code-belongs/, https://crosspad.app/docs/concepts/manifesto/

A change that breaks a docs page (command, output, path) opens an issue in CrossPad/crosspad-docs.

## Build

Day to day: `cmake --preset linux-debug && cmake --build --preset linux-debug` (`macos-debug`, `windows-debug`; on Windows from an x64 Native Tools prompt), run `bin/CrossPad` (`bin\CrossPad.exe`), test with `ctest --preset linux-debug`. The `*-release` presets build into `build-release/` what the installers hold. Installers: CPack, described in `packaging/`; install notes in `docs/installing.md`; CI (`.github/workflows/build.yml`) builds, tests, packages and smoke-tests all three systems on every pull request. Gotchas the site does not need:

- `scripts/install_desktop.sh` puts CrossPad into the Linux application list and the dock (window class `CrossPad`); `--remove` takes it out.
- `scripts/run.sh` builds (Linux/macOS, Ninja, Debug) when `bin/CrossPad` or `build/` is missing or any source under `src/`, `lib/crosspad-core/src` or `lib/crosspad-gui/src` is newer than `bin/CrossPad`, then launches it. CMake also has a `run` target.
- `bin/CrossPad --versions` prints one `APPVER: <component> id=… commit=… ref=… dirty=…` line per core / gui / app it was built with, then `APPVER: end count=N`, and exits — the simulator's answer to the firmware's APP_VERSIONS, used by the app manager.
- SDL2: Linux uses the system's (`libsdl2-dev`); Windows and macOS fetch a pinned release and link it static (`packaging/sdl2.cmake`). `-DCROSSPAD_SYSTEM_SDL2=ON|OFF` overrides.
- Linux: `libdbus-1-dev` is only needed for `USE_BLE` (SimpleBLE); without it configure with `-DUSE_BLE=OFF`. `libpipewire-0.3-dev` is optional: without it CMake prints "PipeWire dev headers not found" and the virtual sinks fall back to `pactl` at runtime.
- Platforms: the simulator runs on Linux, Windows and macOS. Serial ports (`src/uart/PcUart.cpp`: the virtual USB/UART jack, the serial monitor app, `Capability::Usb`) work on Windows (COM ports) and Linux (`/dev/ttyACM*` and `/dev/ttyUSB*` through termios; any tty path saved as `uart_port` in `device_preferences.json`, a `socat` pty pair for instance, opens too) and macOS (`/dev/cu.usb*`, the same termios code). On macOS the window and its events run on the process's first thread (`src/freertos/posix_main_thread.h`); `docs/building-macos.md` lists what is checked in CI and what by hand.
- `ctest -LE gui` skips the tests that need a display (`gui_integration`, and `gui_audio_citest`, which is also labelled `flaky`); `ctest -L gui -LE flaky` runs the stable GUI ones (a minute with `-j7`; `gui_encoder_walk` is the longest, `gui_pad_edits` saves and discards edits in the Sampler).

### CMake Options

| Option | Default | Description |
|---|---|---|
| `USE_MIDI` | ON | MIDI I/O via RtMidi (FetchContent) |
| `USE_AUDIO` | ON | Audio via RtAudio + FM synth (FetchContent) |
| `USE_BLE` | ON | BLE MIDI via SimpleBLE (FetchContent; `libdbus-1-dev` on Linux) |
| `USE_VIRTUAL_AUDIO` | ON | OS-visible virtual audio sinks (system mixer) |
| `CROSSPAD_SYSTEM_SDL2` | ON on Linux, else OFF | The system's SDL2 instead of the pinned static one |
| `USE_PIPEWIRE` | ON (Linux) | Native PipeWire virtual sinks/source; falls back to `pactl` at runtime when the daemon or dev headers are unavailable |
| `BUILD_TESTING` | ON | Catch2 tests (`crosspad_tests`, `gui_tests`). OFF = release build: the App Store app and `CROSSPAD_DEV_BUILD` are left out |
| `LV_USE_DRAW_SDL` | OFF | SDL GPU-accelerated drawing |
| `LV_USE_LIBPNG` | OFF | PNG decoding |
| `LV_USE_LIBJPEG_TURBO` | OFF | JPEG decoding |
| `LV_USE_FFMPEG` | OFF | Video playback |
| `LV_USE_FREETYPE` | OFF | FreeType font rendering |
| `CROSSPAD_FW_KIT` | `full` | Firmware kit (`config/fw_kits/<kit>.json`): which apps reach the launcher and the binary's name (§ Firmware kits) |
| `ASAN` | unset | AddressSanitizer (Debug, non-MSVC only). Not declared anywhere: only `if (ASAN)` reads it, so pass `-DASAN=ON` |
| `CROSSPAD_FIRMWARE_DIR` | (empty) | A platform-idf checkout: build *its* crosspad-core, crosspad-gui (with its fonts), apps and LVGL instead of this repo's pins (defines `CROSSPAD_BOARD_FIRMWARE`). Required for the browser build |
| `CROSSPAD_EXTRA_APPS` | (empty) | More app directories to build (`;`-separated), e.g. the apps a board installed beside its firmware's own; one with the same name replaces it |
| `CROSSPAD_WEB_OUT` | `build-*/web` | Browser build only: where `CrossPad.{mjs,wasm,data}` go |
| `CROSSPAD_WEB_ASSETS` | (empty) | Browser build only: a board's mirrored assets partition (with a `.pulled` stamp) preloaded as `/assets`; empty = `bin/assets` |

### Browser twin (WebAssembly)

`cmake --preset web-twin && cmake --build --preset web-twin` (emsdk sourced) ->
`build-web/web/CrossPad.{mjs,wasm,data}`: the firmware of `../platform-idf` in a
web page. The pages that run it (live twin of a board over Web MIDI, standalone
emulator), board-data and test tools, the build wrapper and the docs live in
[CrossPad/crosspad-web-twin](https://github.com/CrossPad/crosspad-web-twin),
which has this repository as a submodule; it sets `CROSSPAD_WEB_OUT` (where the
build goes) and `CROSSPAD_WEB_ASSETS` (a board's mirrored assets partition).
Browser-only code here is `src/wasm/` (bridge over `src/twin/Lockstep.cpp`, Web MIDI/Audio/Serial, the
board's data and `src/wasm/board/` headers for its Settings/Firmware apps,
threads as fibers, `fibers.cpp`). `--lcd` (any build) makes the display
the LCD alone.

### Fullscreen (`--fullscreen`, not in the browser build)

The LCD alone over the whole monitor, no device body. The display is 480x270
(16:9, 4x on 1920x1080; `CROSSPAD_FULLSCREEN_RES=WxH` overrides, at least
320x240), scaled by SDL's logical size with integer scaling and nearest pixels
(`sdl_hal_fullscreen()` in `src/hal/hal.c`), the mouse mapped back to display
pixels. The top bar and the apps lay themselves out by the size of the area
they get, and are pixel-identical to the board's at 320x240. Settings -> Window
-> *Fullscreen: force 4:3* (`fullscreen_4x3` in `device_preferences.json`)
makes it 320x240 with bars; switched while fullscreen, the simulator restarts
itself (`pc_fw::restartSelf()`), with `--hires` it applies at once. In `--lcd` and fullscreen the control port's
`click`/`drag` `lcd` space and `screenshot` are the display itself.

`--hires` (with `--lcd`: a resizable window; with `--fullscreen`: the monitor)
gives the display the window's own pixels instead: the UI scale (crosspad-gui's
`design/cp_scale.h`) is how many times 320x240 fits, in quarter steps (4.5 on
1920x1080). Screens pass lengths through `CP_S()` and getters through
`cp_unscale()`, identities at scale 1; `src/hires/` defines the Montserrat fonts
(the bitmap fonts at scale 1, TTF at the scale otherwise) and draws the pixel
faces at a whole multiple. While an edge of the window is
dragged the last frame follows it stretched, and the screens are built again
for the new size: continuously where that takes 50 ms or less, else as soon as
the size rests for 100 ms (`src/hires/PcHires.cpp`). Screens size in pixels, so
a new area always needs a build; the app in front is started again (its page
and scroll are not kept). Apps drawn dot by dot for 320x240 (`fixed_size_app()`:
ACID, Beat Flow, Drift, GRAIN, DOOM, SDR) get a display of that size, magnified to the window.

F11 (or Settings -> Window) switches between fullscreen and a window in
`--lcd`/`--fullscreen` runs: at once with `--hires` (`sdl_hal_hires_fullscreen()`,
then PcHires.cpp follows the window's size), else by restarting with the other
flag. Quitting: Alt+F4, Settings -> Window -> *Quit CrossPad*, or Power off.

Waveforms: at scale 1 the board's pictures; above it a low and a high of 16
bits per display column, drawn as one mask by crosspad-gui's `WaveShape`. The
Sampler gets its columns from `src/audio/sampler/PcWaveColumns.cpp`, the
Recorder, Slicer and PitchPlay from core's overview (`fineOverview()`).

The board's meters show the simulator's counterparts (`PcGuiPlatform`,
`PcHostStats.cpp`, `pc_platform_set_meters()`). Transport bar: the voices
sounding in every engine (sampler, pitched, FM; no ceiling) and, as CPU, the
audio render's share of its block. Status bar (Settings -> Display, the CPU /
MEM / FPS columns): C1 is the LVGL thread and C0 the process's other threads
(100 % = one core), DSP the longest render pass and XR the blocks an output
missed, RAM / MIN the computer's free memory and its lowest, PS / BLK LVGL's
pool (what PSRAM is to the board's UI), FPS the frames drawn.

### A view of a connected CrossPad (`--follow`)

`bin/CrossPad --follow [port]` shows live what the CrossPad on USB shows. Two
looks: the device with its pads' LEDs and a strip on top (the default), or the
screen only, in the panel's 4:3 and sharp at any size. Tab switches and is
remembered, `--look=device|screen` decides for one start, `--fullscreen` (F11 in
the screen look) is the monitor, Escape closes. The simulator's LIVE button (up
beside the pads while a CrossPad is on the MIDI input) and Settings -> Window ->
*Show the connected CrossPad* open it, the strip's *Simulator* button goes back,
and the CrossPad itself opens it (REPS: SHOW ON PC) when a simulator is running.
`--auto`, what the Linux application entry starts, is the view when a CrossPad
is connected and the simulator when none is. `port` is a part of the MIDI port's name, or
`tcp:<host>:<port>`. The view is a process of its own (`src/twin/Follow.cpp`):
silent, no serial port, no BLE, its settings (the board's) in
`<profile>/follow`, a control port only when `CROSSPAD_REMOTE_PORT` names one.

- The strip says LIVE, CATCHING UP, DIFFERENT VERSION or NOT CONNECTED. Gone,
  the CrossPad's last picture stays, dimmed, and nothing changes it: the
  CrossPad alone decides (`src/twin/LiveView.cpp`).
- The view operates the CrossPad (SysEx `1F 0D`, crosspad-core
  `live/InputWire.hpp`, firmware with `caps=input`): mouse on the screen, the
  drawn pads, knob and power button, wheel, the pad keys, and the control port's
  `click`, `drag`, `pad_*`, `encoder_*`, `power_*`. `Control.cpp` sends them and
  draws nothing: what the CrossPad did comes back in its mirror. The CrossPad
  refuses what waits for a hand (its USB question, a text field) and says so in
  the view; its Settings -> USB -> *Control from computer* turns it off. In a
  view the CrossPad's copy of the card and its engines stay read-only: a change
  is made there, by its own apps.
- What no input decides comes as state sections (SysEx `1F 0C`, crosspad-core
  `crosspad/live/`, sent by crosspad-gui `twin/state_feed.h`): transport, song,
  kit, freeze and bounce, LEDs, meters. In a view the engines are fronts of that
  model (`LiveSongEngine`, `LiveSequencer`, `LiveSampleTools`), so the apps run
  unchanged; what would change something is refused. A firmware without
  `caps=state` in `TWIN_HELLO` is followed by its inputs alone, and the strip
  says so.
- The CrossPad's card comes over by itself (SysEx `1F 0E`, crosspad-core
  `live/CardWire.hpp`, firmware with `caps=files`) into
  `<profile>/boards/<card id>/`, a copy the program keeps: what is changed there
  by hand is lost, and `setCardReadOnly()` keeps the engines from writing.
  `CardMirror.cpp` fetches it: what is open first, then what was just written,
  kits' and songs' `.json`, small files, samples while nothing plays. A sample
  on the simulator's own card (`sdcard_path`) is recognised by size and CRC and
  copied from there. `LiveCard.cpp` has the kits, the song, the patterns and the
  open kit's unsaved edits read again when a file changed. The strip counts what
  is still to come. A folder without the marker file is left alone.
- Nothing of the screen is sent. The board mirrors what its LVGL read
  (crosspad-gui `twin/twin_mirror.h`, firmware v1.1.1 and later) and
  `src/twin/Lockstep.cpp` replays it at the board's ticks; the browser twin
  runs on the same file. `BoardLink.cpp` is the conversation (keepalive,
  `TWIN_STATE` as the safety net), `Port.hpp` what carries it (MIDI, or a
  socket). Protocol: platform-idf `docs/subsystems/twin-protocol.md`.
- A view opened late gets to the CrossPad's page by the app's **place**
  (crosspad-gui `twin/place.h`: a tab, a tool, a selection; section 8). An app
  with pages has one; a new page or mode goes into it.
- An app that is more than its inputs sends its state too, its **feed**
  (crosspad-gui `twin/app_feed.h`): REPS from 0.2.0 (an older one is not shown;
  it says so), Mixer, Pad mixer, ACID, GRAIN, Drift, FX Pad. In a view such an
  app plays, saves and switches nothing (`app_feed::following()`).
- The view offers what the CrossPad offers (section `Apps`,
  `crosspad_app_set_layout()`), so an app of another kit shows only when it runs
  there. REPS and the synths are in the `full` kit for that (`include`) and not
  in the simulator's own launcher (`offeredAtHome()`).
- Firmware, *Load App from SD* and the MODE map's *More* belong to the CrossPad:
  its slots, store and installs are not told, so the view says that and
  `Control.cpp` (`unseen()`) sends no touch or turn into them.
- What comes from the port is another program's: every length, index and
  number is checked where it is read, REPS' state field by field
  (`RepsFeed.hpp`), and a state with one wrong is not shown. `ctest -R
  twin_fuzz` sends a view rubbish; run it on an `-DASAN=ON` build after a
  change there. A CrossPad's request opens one view at a time, one request in
  5 s counts, and only the CrossPad on the simulator's MIDI input is heard.
- Settings has the
  CrossPad's rows (`twin::realBoard()`); what is on the pages only the board
  has is not shown.
- On Windows a MIDI port serves one program: a simulator that holds the
  CrossPad's lets go of it within 3 s while a view is open, and takes it back
  after (a named event, `twin_view::needsMidiPort()`). Another program that
  holds it is named as the reason on the picture.
- Without a board: `CROSSPAD_TWIN_LISTEN=19912 bin/CrossPad --lcd` plays the
  CrossPad with the firmware's own mirror, `bin/CrossPad --follow
  tcp:127.0.0.1:19912` is its view. `python3 scripts/twin_check.py` does both
  headless and compares them picture by picture; `python3 scripts/live_check.py`
  (half a minute) plays, freezes and changes the kit on one and looks for it on
  the other, `python3 scripts/card_check.py` (12 s) edits, saves and records on
  one and times it on the other, `python3 scripts/control_check.py` (20 s) makes,
  saves and plays a pattern from the view alone. `CROSSPAD_TWIN_FILES=off` and
  `CROSSPAD_TWIN_INPUT=off` play a firmware without that channel; the control
  port's `twin_ask` (`"up":1`) raises a question only a hand may answer.
- `python3 scripts/view_walk.py [--apps ...]` touches everything on every app's
  first screen and compares the two, seen from the start and joined late: run it
  after a change to an app, its place or its feed. The synths and REPS are walked
  on their kits' binaries (`build-<kit>`). `ctest -R twin_places` sends wrong
  places to every app (`tests/test_place_fuzz.py <binary> 250` for more, on an
  `-DASAN=ON` build).

### Runtime apps

Apps installed and removed while CrossPad runs, from `<profile>/apps/<id>/`
(`docs/runtime-apps.md`: writing one, the messages, trust). `src/runtime/`:
`AppPackage` (the folder, the manifest, `--install-app` / `--remove-app` /
`--list-apps`), `RuntimeApps` (the registry and the launcher follow the folder,
looked at once a second), `Coprocess` + `AppLink` + `AppProtocol` (a process and
its JSON lines on stdin/stdout), `ProcessApp` (its screen), `NativeApp`
(`dlopen`, not on Windows). `sdk/python` is staged into `bin/assets/python`,
where a process app finds it: a package that ships the assets ships the SDK.
`cmake/plugin_sdk.cmake` makes the native SDK and the hash of the headers a
library is checked by. Tests: `ctest -R runtime`.

### Compile Defines

The `CrossPad` target gets: `PLATFORM_PC=1`, `USE_LVGL=1`, `CP_LCD_HOR_RES=320`, `CP_LCD_VER_RES=240`, `CROSSPAD_REGISTER_APP_NAMED_FUNCTIONS=1`, `CROSSPAD_MAX_APPS=64`, the build's `CROSSPAD_CORE_REV` / `CROSSPAD_GUI_REV` / `CROSSPAD_PC_VERSION` and the kit's `CROSSPAD_FW_KIT_*` / `CROSSPAD_FW_STANDALONE_APP` / `CROSSPAD_FW_TOP_BAR`, plus `USE_MIDI=1`, `USE_AUDIO=1`, `USE_BLE=1`, `USE_VIRTUAL_AUDIO=1` when those options are ON, and `CROSSPAD_DEV_BUILD=1` when `BUILD_TESTING` is ON. On Linux and macOS `lv_async_call` is the simulator's (`GuiThread.cpp`; LVGL's is compiled as `lv_async_call_direct`).

### Core / GUI version gate

`src/crosspad_deps.hpp` declares the crosspad-core / crosspad-gui versions this simulator was written against (today core 2.67.0, gui 2.31.1; major mismatch is `#error`, minor/patch drift a `#warning`). Bump it together with the `lib/` submodules, after building and running against them. Keep the pins in step with what platform-idf's `main` uses.

## Architecture

### Entry Points & Init Flow

`src/main.cpp` is the only entry point: `main()` handles `--versions`, then the firmware-slot arguments (`--fw-slot`, `--recovery`, and `--boot`, which starts the boot slot and ends there; § Firmware kits), installs the shutdown signal handlers and becomes the LVGL thread (the process's first, as Cocoa wants it): it opens the SDL window, calls `crosspad_app_init()` and runs the LVGL loop on `crosspad_app_tick()`, asleep between passes until LVGL's next timer (at most 5 ms, 10 ms at rest: the window's events are polled) or until `pc_gui::post()` or a control-port command wakes it; once that reports the boot finished (the launcher is built) it attaches the board's screen-wide swipes to the mouse and starts the remote control server (`remote::start`).

Every way out -- the window's close, Power off, SIGINT/SIGTERM, a restart into another slot -- is `crosspad_app_quit()`, from any thread: the loop ends, `main()` ends and joins the tasks (`vTaskEndScheduler()`), runs `crosspad_app_shutdown()` (the default sink back, the virtual sinks gone) and ends the process without destructors, because a download or a device may still hold a thread.

### Tasks

Code shared with the board, and this repo's own workers, use FreeRTOS's API; `src/compat/freertos/` is the part of it in use, on `std::thread`. Tasks run in parallel, as on the board's two cores: state two of them touch needs a lock or an atomic. Stack size, priority and core are ignored. A long-lived worker is a task (`xTaskCreate`, waiting in `vTaskDelay()`, a queue or a semaphore), so it ends and is joined at the shutdown; ending it unwinds it out of that wait, so a destructor that waits on a semaphore has to be `noexcept(false)`. A call that isn't there is added to those two files. ThreadSanitizer finds what is shared without a lock: `-DCMAKE_C_FLAGS=-fsanitize=thread -DCMAKE_CXX_FLAGS=-fsanitize=thread` in a build directory of its own, run under `setarch -R`.

`crosspad_app_init()` in `src/crosspad_app.cpp` runs on the LVGL thread and hands the slow part to a worker:
1. `pc_fw::boot()` — which firmware slot this binary is, and that firmware's own settings in place before they are read
2. `pc_platform_init()` — creates singletons (EventBus, Clock, PadManager, LedController, Settings, GuiPlatform); the pad animation tick
3. `stm32Emu.init()` — builds emulator window, returns 320x240 LCD container; the saved SD card folder is mounted
4. `boot_splash_begin()` — crosspad-gui's cold-boot splash, the first thing on the panel (~2 s, the emulated pads go along); `CROSSPAD_NO_SPLASH=1` in the environment skips it, as the GUI test harness does
5. `MidiInputHandler` (registered as the `IMidiOutput`) and `Stm32MessageHandler`
6. The `boot_dev` worker task brings the devices up behind the splash: MIDI (`midi_devices::open()`: the saved ports, else the first whose name contains "CrossPad", else the first that is not ALSA's Midi Through; NoteOn/Off → PadManager, CC → Encoder, SysEx → Stm32MessageHandler; `CROSSPAD_NO_MIDI=1` touches no port), BLE MIDI, the audio slots (`audio_devices::open()`: RtAudio devices, virtual sinks) and the engine (`audio_engine::start()`: FM synth, sampler, mixer, song engine, `PcAudioModule`)
7. Then `crosspad_app_tick()` on the LVGL thread runs `boot_finish()`: app registration (`AppRegistry_InitAll()`, generated at configure time, § App System), `initStyles()`, the orchestrator's app list, the sockets' wiring (`jack_wiring::start()`) and `LoadMainScreen()` — the home screen `CrosspadSettings::launcherStyle` picks (Settings → Display: the pad map, the default; the icon grid; the list)

### Source Layout

```
src/
  main.cpp                      — the command line, the window and LVGL's loop
  crosspad_app.cpp              — the boot, the launcher, the window's modes, the shutdown
  DevicePrefs.cpp               — device_preferences.json: one table of keys
  crosspad_deps.hpp             — required crosspad-core / crosspad-gui versions
  hal/hal.c                     — SDL2 HAL (display, mouse as the touch panel -- its own driver, so crosspad-gui's touch_gesture can wrap it --, keyboard)
  hal/encoder.cpp               — the encoder (wheel, middle button, control port), read on LVGL's timer like the board's, with its speed-up
  compat/                       — ESP-IDF's headers for the board's code; freertos/ is FreeRTOS's API on threads (§ Tasks)
  stm32_emu/                    — the default window: DeviceFront (a render of the device's front, `front/*.png`, with LEDs, pressed pads,
                                  knob and power button over it), jack panel (a cable per connected socket, an outline per
                                  empty one; click = device list; the second USB is in while on mains, I2C has nothing
                                  behind it), SD slot, RST (restarts the simulator), keyboard capture;
                                  JackWiring joins the sockets to audio slots, MIDI ports and the serial port
  midi/                         — MidiDevices (which ports are open, where their messages go), PcMidi (RtMidi), PcBleMidi (SimpleBLE)
  audio/                        — AudioEngine (the sound, no device and no window in it), AudioDevices (what OUT 1/2 .. IN 3/4 are open on,
                                  the lists, the route watch), RtAudio output/input, audio module, sampler/ (core's SamplerEngine: kits, pitched; its README),
                                  pipewire/ (Linux virtual-audio backend, see docs/virtual-audio.md), virtual/
  synth/MlPianoSynth.cpp        — ISynthEngine impl wrapping ML_SynthTools FM engine
  sequencer/, song/             — PC ports of the pattern sequencer and core's song engine
  sampletools/                  — the Recorder's and the Slicer's platform port
  fw/                           — firmware kits, the card's library and slots A/B (§ Firmware kits)
  runtime/                      — apps installed while it runs (§ Runtime apps)
  uart/, updater/               — PcUart (serial ports, Windows COM API; stub elsewhere) and the self-updater
  twin/                         — the view of a connected CrossPad (§ A view of a connected CrossPad)
  remote/RemoteControl.cpp      — TCP server (localhost:19840, `CROSSPAD_REMOTE_PORT`) for MCP integration
  remote/VerbsUi.cpp, VerbsEngine.cpp — its commands, a function and a table line each (Verbs.hpp)
  remote/ControlJson.cpp        — JSON of the verbs the board answers too (§ Remote Control Server)
  pc_stubs/
    PcPlatformStubs.cpp         — PC impls: PcClock, PcLedStrip, PcKeyValueStore, PcGuiPlatform, etc.
    PcApp.hpp                   — the App class, which is crosspad-gui's App (AppBase)
    PcEventBus.cpp              — the IEventBus
    PcSubprocess.cpp            — child processes through posix_spawnp(), never fork() (a forked child of this many-threaded process could hang on an allocator lock)
    PcHttpClient.cpp            — HTTP for the App Store / updater
    pc_platform.h               — public API: pc_platform_init(), OUT2/input setters, LED readback, PC-only settings (update check, USB autoconnect, SD path)
  apps/settings, citest, update, firmware — built-in apps
  apps/crosspad-*/              — installed apps (submodules)
lib/ml_synth/                   — vendored ML_SynthTools FM synth engine
lib/crosspad-core/              — submodule: portable C++ library
lib/crosspad-gui/               — submodule: shared LVGL UI components
lvgl/                           — upstream submodule
config/fw_kits/                 — firmware kits (§ Firmware kits)
scripts/
  app_manager.py                — Python app manager (wrapper for crosspad-apps core)
  run.sh                        — Smart build+run script
  sim_start_stress.py           — start an isolated instance N times, classify each start
  audio_latency.py              — ms from a note to the sound server, breaks in a tone, silent (§ Audio Pipeline)
  encoder_walk.py               — every screen with the encoder and the power button alone: what is unreachable, unseen, a trap
  make_fw_package.py            — a kit's binary as a firmware package on the card
  device_front/                 — remakes src/stm32_emu/front/ from the enclosure model (not in this repo): `blender -b --factory-startup
                                  --python render_glb.py -- <crosspad.glb> <out.png>`, then `python3 compose.py <out.png>`; positions in geometry.py
tests/                          — Catch2 tests (ctest labels: gui, flaky)
docs/                           — design notes; instructions.md is the in-app Help text
```

### Submodules

**Shared libraries** (in `lib/`):

- **crosspad-core**: Portable C++ library — AppRegistry, IEventBus, PadManager, PadLedController, CrosspadSettings (IKeyValueStore), Stm32MessageHandler, platform interfaces (IClock, IMidiOutput, ILedStrip, IAudioOutput, ISynthEngine). Originally an ESP-IDF component; sources are auto-discovered (`file(GLOB_RECURSE)`) in CMakeLists.txt, minus `SyncEventBus` and `Stm32Manager`.
- **crosspad-gui**: LVGL UI components — theme, styles, launcher, status bar, widgets (keypad buttons, spinbox, radial menu, VU meter, file explorer, DFU panel, modals/toasts). Originally an ESP-IDF component; `.cpp` and `.c` sources (fonts, icons) auto-discovered.
- **lvgl**: LVGL v9.x graphics library

**Installable apps** (in `src/apps/crosspad-*/`, managed by app manager):

- **crosspad-appstore**: the App Store (PC only). It hides itself from its own list, so it cannot remove itself, and release builds (`BUILD_TESTING=OFF`) leave it out
- **crosspad-mixer**, **crosspad-piano**, **crosspad-instructions**, **crosspad-serial-monitor** (needs serial ports: Windows and Linux), **crosspad-sampler**: Installable via `python3 scripts/app_manager.py install <name>` or via the App Store UI
- **crosspad-sequencer**, **crosspad-arrange** (it registers the Song app too; crosspad-song is not installed beside it), **crosspad-pad-mixer**, **crosspad-recorder**, **crosspad-slicer**, **crosspad-pitchplay**, **crosspad-dawcontrol**: the board's apps, with the platform services they need wired here -- the pattern sequencer and metronome (`src/sequencer/PcSequencer.cpp`, scenes in `<sdcard_path>/crosspad/sequences.json`), core's song engine (`src/song/PcSongEnginePort.cpp`, projects in `<sdcard_path>/SONGS`, bounces from the mixer's third "Rec (pads)" bus), the sample tools (`src/sampletools/`), per-pad levels (`PcPadMix` in `PcSamplerPort.cpp`) and `stm32MessageHandler` for DAW Control (no hub on PC, so no launch buttons)
- **crosspad-reps**: finger-drumming lessons, the app of the `reps` kit and, by `include` in `config/fw_kits/full.json`, of the full one
- **crosspad-doom**, **crosspad-pong**: games, each the app of its firmware kit (§ Firmware kits); a kit-only app is left out of the other kits' launchers

### App Management

Apps are installed as git submodules in `src/apps/crosspad-*/`. CMake auto-discovers them via `file(GLOB)`. The app manager (`scripts/app_manager.py`) wraps the shared [crosspad-apps](https://github.com/CrossPad/crosspad-apps) core: it downloads `crosspad_app_manager.py` anonymously over HTTPS (with a `gh api` fallback), caches it in `scripts/.cache/` and re-checks upstream at most hourly. The site documents only the platform-idf front end (`idf.py app-*`, https://crosspad.app/docs/reference/cli/) and, for this repo, `new`; the PC commands are:

```bash
python3 scripts/app_manager.py list              # List available apps
python3 scripts/app_manager.py install mixer     # Install an app
python3 scripts/app_manager.py remove mixer      # Remove an app
python3 scripts/app_manager.py update --all      # Update all installed apps
python3 scripts/app_manager.py sync              # Sync manifest with disk
python3 scripts/app_manager.py new my-app --name "My App"   # New app from the template
python3 scripts/app_manager.py                   # Launch interactive TUI
```

**After install/remove:** `cmake -B build -G Ninja && cmake --build build` (CMake reconfigure picks up new sources).

### Platform Abstraction Pattern

crosspad-core defines portable interfaces; this repo provides PC implementations:

| Interface | PC Implementation | Notes |
|---|---|---|
| `IClock` | `PcClock` (std::chrono) | |
| `IEventBus` | `PcEventBus` (src/pc_stubs) | `post*()` queued to a dispatch task, `send*()` synchronous |
| `ILedStrip` | `PcLedStrip` | 16 virtual RGB pixels, readable via `pc_get_led_color()` |
| `IMidiOutput` | core's `MidiInputHandler` → `PcMidi` / `PcBleMidi` | `MidiInputHandler` is what `setMidiOutput()` registers; it fans out to `PcMidi` (`setUsbOutput`) and `PcBleMidi` (`setBleOutput`) |
| `IAudioOutput` | `PcAudioOutput` behind `PcAudioModule` | The module is registered with `getPlatformServices().setAudioModule()`; its output streams wrap `PcAudioOutput` (OUT1, OUT2). `setAudioOutput()` is not used on PC |
| `ISynthEngine` | `MlPianoSynth` | FM synth, swappable via `getPlatformServices().setSynthEngine()` |
| `IKeyValueStore` | `PcKeyValueStore` | `~/.crosspad/preferences.json` (`%USERPROFILE%\.crosspad\` on Windows), written once in the UI's next pass when a value changed |
| `IGuiPlatform` | `PcGuiPlatform` | Display dimensions, update notifications |

Singletons accessed via `crosspad::getPadManager()`, `crosspad::getEventBus()`, etc. — initialized in `pc_platform_init()`.

### Platform Capabilities

crosspad-core provides a bitflag-based capability query system (`crosspad/platform/PlatformCapabilities.hpp`). Platforms declare what they support; apps query at runtime instead of null-checking interface pointers.

**Available flags** (`enum class Capability : uint32_t`): `Midi`, `AudioOut`, `AudioIn`, `Synth`, `Pads`, `Leds`, `Encoder`, `Display`, `Persistence`, `Vibration`, `WiFi`, `Bluetooth`, `Usb`, `Imu`, `Stm32`, `Sequencer`, `Http`.

**API:**
- `setPlatformCapabilities(caps)` — set all flags at once (call during init)
- `addPlatformCapability(cap)` / `removePlatformCapability(cap)` — modify at runtime
- `hasCapability(cap)` — true if ALL specified flags are present
- `hasAnyCapability(caps)` — true if ANY specified flag is present

**PC sets:** base caps (Pads, Leds, Encoder, Display, Persistence) in `pc_platform_init()`. Midi, Synth, AudioOut (via `setAudioModule`), Http and Bluetooth are added by core's `PlatformServices` setters as the devices register; `AudioIn` is not set on PC (`pc_platform_set_audio_input()` only stores the pointer); `Usb` follows the serial link (Windows and Linux).

### App System

Apps are registered with crosspad-core's `AppRegistry` through the `_register_<Name>_app()` functions `REGISTER_APP` / `REGISTER_APP_PL` define — no static registrar objects. The `App` class is crosspad-gui's (`AppBase` CRTP; `src/pc_stubs/PcApp.hpp` only includes it), the same as the board's: `start()` builds the UI and pushes the app's pad logic, `destroyApp()` pops it, and crosspad-gui's `AppOrchestrator` runs the launcher. Apps get pads through that pad logic (`IPadLogicHandler`) and everything else through `IEventBus` subscriptions.

**Adding a new app:** use `REGISTER_APP(Name, …)`, `REGISTER_APP_PL(Name, …)` (with pad logic, as the app template does), or define `void _register_<Name>_app()` in a `.cpp` under `src/apps/`. At configure time crosspad-core's `cmake/crosspad_app_registry.cmake` (`crosspad_generate_app_registry()`) scans `src/apps/` for all three and writes `build/app_registry_init.cpp` (a firmware kit's own apps only; no App Store with `BUILD_TESTING=OFF`), whose `AppRegistry_InitAll()` `crosspad_app_init()` calls — no hand-written call needed. Reconfigure after adding the file.

### Event & Input Flow

```
Pad click (crosspad-gui VirtualPadGrid), pad key or MIDI NoteOn → PadManager::handlePadPress()
  ├→ PadLedController (LED animation)
  ├→ IEventBus::postPadPressed() → subscribers
  └→ IPadLogicHandler::onPadPress() (the active pad logic)

MIDI CC1 → Stm32EmuWindow::handleEncoderCC() → encoder rotation
MIDI CC64 → encoder button press
MIDI SysEx → Stm32MessageHandler → PadManager LED updates
```

A note from MIDI (and the control port's pad verbs) is played on the thread it
arrives on, as on the board: it does not wait for a picture. What it sounds
through takes it at its own frame (§ Audio Pipeline). So a pad logic's
callbacks run beside the LVGL thread; what they have for the screen goes through
an atomic, a queue or `lv_async_call()`. CC and SysEx go to the LVGL thread.

Host input (`src/stm32_emu/`): mouse click on a pad; mouse wheel turns the encoder, middle click presses it; the right mouse button, Space or Ctrl is the power button (tap = back, hold 0.5 s = drawer); U toggles the volume overlay; Escape goes to the home screen (in a `standalone` kit it is the power click). With keyboard capture on (always FOCUS with `--lcd`, `--fullscreen` or `--hires`, which draw no body and so no capture button), `1234 / QWER / ASDF / ZXCV` are the pad rows top to bottom (GLOBAL mode, system-wide, is Windows only). OFF turns only the pad keys off; the shortcuts still work. `docs/instructions.md` (the in-app Help text) has the user-facing version.

**Encoder only.** Everything on the panel works without a mouse, as on the
board; the rule is at the top of crosspad-gui's `components/nav_group.h`.
After a change to a screen run `scripts/encoder_walk.py --apps <App> -v`
(headless, its own profile and card; `--shots DIR` for pictures, `--mode
wide|hires` for the other layouts). A control it lists as unreachable goes
into the app's group; one with another way in goes into its `OTHER_WAY`.

### Audio Pipeline

```
App noteOn/noteOff → MlPianoSynth (ISynthEngine, registered via PlatformServices::setSynthEngine)
  → PcAudioModule: process(), called by the device → AudioMixerEngine (Input 1, Input 2, Synth, Sampler, Pitched, Click, Song, Preview channels; buses OUT1, OUT2 and the "Rec (pads)" capture bus)
      (without the crosspad-mixer app: a plain node chain of synth, sampler and pitched nodes)
  → PcAudioOutput::write() (AsyncResampler)
  → the device's callback, at the device's rate: PipeWire's own stream on Linux (PwProducer), else RtAudio (WASAPI, CoreAudio, ALSA)
  → VU meter timer: pcAudio.getOutputLevel() → crosspad_gui::vu_set_levels()
```

A note begins at its own frame, not with the next block (crosspad-core's
`audio/NoteTime.hpp`, `NoteQueue.hpp`). `RenderClock` lays the time of day on the
render's frames, so notes from outside keep their distance to one another for a
delay that is the same for all of them; the sequencer runs ahead of what is
heard (`MetronomeNode::setLead()`) and names the frame of each hit, on the click
to the sample. An event keeps the frame of the note that posted it
(`PcEventBus`). An engine that plays notes has a `NoteQueue` and mixes through
its `render()`; a thread that plays a note it was given earlier holds a
`NoteTime::At`. Notes that came too late are counted in `stats`
(`late_notes`): 0 unless a render stalled.

The device pulls: the first output that is playing has the engine render, on its
own thread, what it is asked for (`PcAudioModule::renderFor()`), so nothing
waits in a ring on the way. Another output at the same time takes its sound
from a ring (`AsyncResampler::read()`), and with none open a thread renders at
the clock's pace. After a change to any of it run `scripts/audio_latency.py`
(Linux with PipeWire, half a minute, silent: a sandbox with a sound server of
its own): the ms from a note to the server, how much they differ, the breaks in a held
tone and how far a pattern is off the click;
`--busy` opens screen after screen meanwhile, `--changes` takes the outputs away
and gives them back.

The engine runs at one rate, `audioEngine.sampleRate` (44100/48000/96000; a
change needs a restart), whatever the devices run at. Every device and virtual
sink is bridged to it by crosspad-core's `AsyncResampler`, which also takes up
the drift between the clocks: never open the engine at a device's rate. A device
that dies (unplugged, sink gone) is closed and tried again (`watchTick()` in
`AudioDevices.cpp`). A socket's list of devices is made anew, beside the UI,
each time it opens.

A generator put on the node chain with `IAudioModule::addNode()` (DOOM's
sound effects) plays on OUT1 also when the mixer engine renders the buses.

### Firmware kits, the library and slots A/B

The board's firmware library and A/B switch, played by simulator binaries
(`src/fw/`). A kit (`config/fw_kits/<kit>.json`, `-DCROSSPAD_FW_KIT=<kit>`)
is one binary: `bin/CrossPad` for `full`, `bin/CrossPad-<kit>` otherwise
(build dir `build-<kit>`, e.g. `cmake -B build-doom -G Ninja
-DCROSSPAD_FW_KIT=doom -DBUILD_TESTING=OFF`). Its descriptor
(`src/fw/PcFwDesc.cpp`, `CPFI-PC1;kit=…`) is what a package is judged by.
`python3 scripts/make_fw_package.py bin/CrossPad-doom` puts it on the mounted
card as `crosspad/firmware/<kit>-<version>/` (`CrossPad.pc`, `icon.bin` from
`config/fw_kits/icons/<kit>.png`, `manifest.json` with the kit's text); the
Firmware app's Library installs it into the slot not running and switches,
which starts that slot's binary (`--fw-slot=A|B`) and ends this process.

- Slots live in `<profile>/fw/slots.json` (+ `slot_a|slot_b/CrossPad.pc`); a
  binary started by hand is slot A, "flashed over USB".
- `bin/CrossPad --boot` is the power button and bootloader: it starts the boot
  slot, and rolls back one that was started on trial and never confirmed
  itself (crashed, killed) -- the card then offers *Try this slot again* /
  *Reinstall*, and the slot booted instead shows a toast.
- A switched-into slot confirms itself 5 s after its boot; a switch away from
  an unconfirmed one is refused, as on the board.
- Each firmware keeps its own `preferences.json` (`fw/settings/<package>.json`,
  saved on a switch, taken back by the slot started); `device_preferences.json`
  (card, audio devices) is shared, as the board shares its list.
- The assets are shared too: a slot's binary gets the starting one's through
  `CROSSPAD_ASSETS`, as both board slots read one assets partition.
- Pad 16 held through the boot (or `--recovery`) switches to the slot holding
  the `full` kit, before the firmware's own app starts.
- A kit with `standalone` starts into that app with no launcher (Escape is the
  power click there); `"top_bar": false` gives it the whole panel.

On Windows a switch and a restart (`pc_fw::restartSelf()`) go through
`CreateProcessW`.

### Windows

`crosspad.manifest` makes the process per-monitor DPI aware (so window sizes are
real pixels: `hal.c` zooms the plain window by the monitor's scaling and keeps
it on the screen), sets the UTF-8 code page (every `char*` path, `getenv` and
`argv` is UTF-8) and allows long paths. The program is a GUI-subsystem one; run
from a console it writes there. A crash leaves `crash.log` and `crash.dmp` in
the profile. The release preset links the Visual C++ runtime in; other builds copy it beside the exe.

## Compatibility with ESP32-S3

This simulator must stay compatible with the ESP32-S3 firmware ([platform-idf](https://github.com/CrossPad/platform-idf)). Key constraints:

- **App interface:** All apps implement crosspad-core's `IApp` interface (business-logic callbacks: `onNoteOn`, `onPadPressed`, etc.). The PC `App` class can be simpler than ESP32's (no sequencer/CLI), but must support the same lifecycle and AppRegistry pattern.
- **PadManager is the single source of truth** for pad state, note mapping, and LED coordination. Always route pad events through PadManager, not directly to apps.
- **Settings persistence** uses `IKeyValueStore` abstraction — ESP32 uses NVS, PC uses filesystem. `CrosspadSettings` singleton must be loaded/saved through this interface.
- **crosspad-gui components** are shared — launcher, status bar, styles. The PC simulator sets `IGuiPlatform` for display dimensions and hooks.
- **LCD resolution** is 320x240 (`CP_LCD_HOR_RES`/`CP_LCD_VER_RES`), matching hardware. The SDL window is larger (800x942, `Stm32EmuWindow::WIN_W/WIN_H`): the device's front with the cables in its sockets round it; the LCD is at (260,155), 1:1. A screen without the room for it gets the whole window scaled down (`sdl_hal_fit_window()`), which the mouse and the control port follow; the screenshot then has the window's size.

### Remote Control Server

The simulator includes a built-in TCP server (`src/remote/RemoteControl.cpp`) on `localhost:19840` (`CROSSPAD_REMOTE_PORT` overrides) for external automation. Started automatically once the boot has built the launcher (the splash is up before it; a client connecting earlier gets refused, so poll `ping`). Protocol: newline-delimited JSON, one object with a `cmd` per line (anything else gets `malformed request`, and HTTP closes the connection: a web page must not get to post a command). It prints `[Remote] Listening on 127.0.0.1:<port>`. If the port cannot be bound (another simulator owns it) the window title reads `NO CONTROL PORT (<port> busy)` and stdout/stderr say `[Remote] !!! NO CONTROL PORT`; `CROSSPAD_REMOTE_REQUIRED=1` makes that exit code 3. Up to 8 clients at once, each on its own thread; the LVGL thread never waits on a socket (a command not answered in 10 s returns `timeout` and is skipped; `ping`, the pads', the synth's notes and the `audio_*` list/set verbs run on the client's thread, never the LVGL one). `screenshot` reads LVGL's own framebuffer, not the SDL back buffer (which came back black now and then after a present).

`twin` reports a view's lock, counters and port (§ A view of a connected CrossPad), and `shot_at` (`tick`, `file`) draws one moment of the CrossPad's clock on either side, for `scripts/twin_check.py`.

Clicks and drags draw a pointer in the window for 1.5 s, so a person sees what the client does (`src/remote/RemoteCursor.cpp`); `screenshot` leaves it out unless `"cursor": true`. The person's own pointer is the system's, in every window mode.

Commands include `ping`, `screenshot` (`"format":"raw"` with `x`,`y`,`w`,`h`: BGRA bytes; the picture is in the reply, and no path a client names is written to), `click`, `drag` (`x1`,`y1`,`x2`,`y2` in `lcd` space by default, `ms`, optional `steps`, `rest_ms` held still before release -- longer than LVGL's momentum window lets go without a flick; the reply comes at once, the drag takes `ms`+`rest_ms`), `top_bar` (which of the transport/status bars is the page, the row's scroll, the drawer, the encoder's focus and where, the last screen-wide swipe), `pad_press`/`pad_release`, `pad_pressure` (`pad`, `pressure` 0-255, the board's `PAD_PRESSURE`), `pad_pan` (`pad`, `value` 0 left .. 64 centred .. 127 right, the board's `PAD_PAN`; the reply's `pan` is what `onPadPan()` got, -64..63), `app_start` (`name`, case-insensitive, the board's `APP_START`), `app_list`, `runtime_apps` (installed runtime apps, their error and last log lines; no verb installs one, § Runtime apps), `power_click`/`power_hold`/`power_press`/`power_release`, `encoder_rotate`/`encoder_press`/`encoder_release`, `key`, `stats`, `settings_get`/`settings_set`, `midi_note_on`/`midi_note_off`, `kit_list`/`kit_load`/`kit_status`, `audio_level`, `audio_out_list`/`audio_in_list`/`audio_out_set`/`audio_in_set`, `mix_lvl`, `led_state`, `pitched_status`, `wave_status`, `smpl_peak`, `smpl_loops`, `seq`, `enc_group` (the encoder's group in order, its focus, what LVGL's walk skips; like `ui_tree` in display pixels, with `lcd_origin` and `scale` as `screenshot` has them), `ui_tree` (every visible widget: place, text, what a press and what the encoder reaches; the board's `UI_TREE`, crosspad-gui `ui_probe.h`), `ui_find`, `lvgl_inv` (the areas LVGL was told to draw again since the last call, the board's `LVGL_INV`: none on a screen at rest), `citest_run`/`citest_status` — the tables at the end of `VerbsUi.cpp` and `VerbsEngine.cpp` are the full list. `stats` has the block's render time and each output's latency (`audio`). The verbs the board answers too (kit_*, led_state, mix_lvl, pitched_status, wave_status, audio_level, pad_*, app_start) read their state through crosspad-core `crosspad/control/`, the same readers the board's CDC verbs use; their JSON is rendered in `src/remote/ControlJson.cpp` and pinned by `tests/test_control_json.cpp` — a reply change there is a protocol change for the MCP.

Used by the [crosspad-mcp](https://github.com/CrossPad/crosspad-mcp) simulator tools.

**Running a test instance beside a user's simulator** (all env, none changes a normal start):

| Variable | Effect |
|----------|--------|
| `CROSSPAD_REMOTE_PORT` | control port (default 19840; never use that for a test) |
| `CROSSPAD_INSTANCE=<id>` | suffix for the PipeWire/Pulse nodes (`crosspad_vin1_<id>`, `crosspad_out_<id>`); defaults to the port when that is not 19840. The pactl fallback's stale-sink cleanup removes only this instance's nodes |
| `CROSSPAD_AUDIO=on\|isolated\|off` | `on` (default without an id): plain names, and the default-sink takeover when `pw_takeover_default` is on (off in a fresh profile). `isolated` (default with an id): real audio, suffixed names, no takeover. `off`: no audio device, no virtual sinks. Anything but `on` with no id uses id `test`. Only the primary `on` instance ever takes the default sink |
| `CROSSPAD_PROFILE_DIR` | replaces `~/.crosspad` (preferences, device_preferences, mixer_state, cache; the SD card path comes from its `device_preferences.json`). The updater's version cache still lives under `$HOME` |
| `CROSSPAD_NO_MIDI=1` | no MIDI ports touched, and no CrossPad's serial port looked for |
| `CROSSPAD_FAKE_BATTERY=ac\|57\|57+` | replaces the host's power reading (`src/pc_stubs/PcPower.cpp`: `SDL_GetPowerInfo` every 5 s, shown through `IGuiPlatform::getPowerSource()`): `ac` = no battery ("AC" in it), `57` = on battery at 57 %, `57+` = on mains |
| `SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software` | headless; the control port's screenshot still works |

`scripts/sim_start_stress.py N` starts an isolated instance N times and classifies each start OK / HANG / CRASH (gdb stacks for a hang, `--gdb` for a segfault); see its `--help`.
## Important Notes

- crosspad-core and crosspad-gui use `idf_component_register()` in their own CMakeLists.txt (ESP-IDF build system). This project bypasses that by globbing their sources in the top-level CMakeLists.txt.
- Third-party code (LVGL, RtMidi, RtAudio, ml_synth) is compiled with warnings suppressed (`/w` on MSVC). Project code uses default warning levels.
- `LV_USE_FS_WIN32` is enabled with driver letter `'C'` for Windows file system access (`LV_USE_FS_POSIX` with `'C'` elsewhere).
- Windows: a crash writes the exception and module+offset to `<profile>/crash.log` and a minidump `crash.dmp` beside it.
- Linux: a crash prints the signal, the thread and a backtrace to stderr and appends it to `<profile>/crash.log` (`src/pc_stubs/CrashHandler.cpp`; off under ASan). LVGL's built-in heap hides use-after-free from ASan: for such a hunt set `LV_USE_STDLIB_MALLOC` to `LV_STDLIB_CLIB` locally.
- A screen that paints its state on a timer sets styles and texts with crosspad-gui's `design/cp_style.h`: LVGL redraws on every set, the same value too, and an idle screen then costs as much as a moving one.
- A Debug build has LVGL's object, style and heap checks (`lv_conf.h`), a third of what the UI costs; a Release build does not. LVGL's demos, examples and ThorVG are not built.
- Docs for where this goes: `docs/plugin-and-daw.md`.
- FetchContent pulls ArduinoJson 7.3.0 (required by crosspad-core settings), RtMidi 6.0.0, RtAudio 6.0.0, SimpleBLE v0.7.3 with fmt 11.0.2 (when `USE_BLE`), and Catch2 v3.5.0 (tests).
- Platform repos stay thin: logic that could run on another platform goes to crosspad-core, UI to crosspad-gui (https://crosspad.app/docs/concepts/where-code-belongs/, https://crosspad.app/docs/concepts/manifesto/).
