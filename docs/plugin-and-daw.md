# CrossPad as a plugin, and as a mini DAW

What stands between today's code and (a) a CLAP plugin, wrapped to VST3 and AU
with [clap-wrapper](https://github.com/free-audio/clap-wrapper), and (b) a small
DAW on the computer. A plan, not a feature. Hosting other people's plugins
*inside* CrossPad is [audio-plugins.md](audio-plugins.md).

Sizes: S up to a day, M a few days, L weeks.

## What is there

- **The engine needs no window and no sound card.** `audio_engine::start(rate,
  kits)` (`src/audio/AudioEngine.*`) builds synth, sampler, pitched instrument,
  mixer, sequencer and song engine. `PcAudioModule::process()` renders one
  block for whoever calls it: its own thread, or the page in the browser build.
- **A block costs little**: 8 us of a 2.9 ms block at rest (Release, a desktop
  CPU); `stats` on the control port has the figure.
- **The render path is ready for a host's thread**: the sampler takes notes
  without a lock, engines are classes in crosspad-core, a node is told the rate
  and the largest block in `onPrepare()`.
- **The UI draws at any size** (`--hires`) into one framebuffer.

## What is in the way

| | Today | Matters for |
|---|---|---|
| The end | The process ends without destructors: engines, LVGL and the threads that wait for a device or the network are the system's to clear. Tasks are joined (`vTaskEndScheduler()`) | plugin |
| One of everything | `getPlatformServices()`, `getPadManager()`, `CrosspadSettings`, `getMixerEngine()`, `getSequencer()`, the file statics of `src/audio/sampler`, `src/song`, `src/sampletools`, the C globals of `lib/ml_synth`, LVGL | a second instance in one host |
| Block size | Fixed at the start (`AudioModuleConfig::frameCount`), at least 128 | plugin, latency |
| Sample rate | Fixed at the start; a change restarts the program | plugin |
| Clock | The render thread sleeps on the system's timer and every output has a ring behind it: 16-22 ms before the device's own buffer | DAW |
| Notes | MIDI goes through the LVGL thread to the PadManager: up to a frame late, not at its sample | both |
| Files | Songs and kits live on a card folder, one per profile | both |

## Steps

1. **The device pulls the engine (M).** OUT 1/2's callback calls `process()`
   for the frames it needs, and the thread remains for when no device is open.
   Needs `process(frames)` up to the prepared size, and a mode of
   `AsyncResampler` without steering for a rate that differs. Takes most of the
   16 ms away, and is the plugin's render call. Wants a listening test under
   load: the ring also hides late wake-ups.
2. **Notes to the engine at their sample (M).** A lock-free queue of note events
   with a frame offset, read by `process()`; the PadManager hears of them
   afterwards, for the lights and the screen.
3. **An end that leaves nothing (S-M).** The tasks end already, on threads that
   are the process's own (`src/compat/freertos`). Left: the threads opened
   beside them, and the statics in an order that can be destroyed.
4. **A plugin with one instance (M, after 1-3).** A CLAP entry: `activate()`
   starts the engine at the host's rate, `process()` passes notes, transport and
   audio, the state is the song's folder packed. The window is SDL's, floating.
   A second instance is refused.
5. **Several instances (L).** Either a context object that owns what the table
   calls one of everything, passed to the engines and the UI (crosspad-core and
   the board with it), or one process per instance with the audio in shared
   memory, which leaves the code alone and costs a block of latency. Try the
   second first; hosts with a sandbox (macOS) may refuse it.
6. **The window in the host's (M).** An embedded view: SDL on the host's window
   handle, LVGL with a global per thread (`LV_ENABLE_GLOBAL_CUSTOM`).
7. **VST3 and AU (S)** through clap-wrapper, signed and tested per host.

The mini DAW needs 1 and 2, then: projects as folders anywhere, opened by a
double click (M); a mouse-and-keyboard layout of Arrange and the Mixer beside
the pads (L); recording and playing more than two stereo pairs at once (M);
plugins as inserts, [audio-plugins.md](audio-plugins.md) tier 4 (L). It does not
need 3-7.
