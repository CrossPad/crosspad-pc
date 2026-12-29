/**
 * @file VerbsEngine.cpp
 * @brief The control port's commands about kits, sound, the sequencer, the
 *        settings and the simulator's own state. Most answer what the board's
 *        CDC verb of the same name does.
 */

#include "Verbs.hpp"

#include "ControlJson.hpp"
#include "RemoteControl.hpp"
#include "apps/citest/CITestApi.hpp"
#include "pc_stubs/pc_platform.h"

#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad/audio/NoteQueue.hpp"
#include "crosspad/app/AppRegistry.hpp"
#include "crosspad/kit/IKitManager.hpp"
#include "crosspad/pad/PadLedController.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/platform/PlatformCapabilities.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad/synth/ISynthEngine.hpp"

#ifdef USE_AUDIO
#include "audio/AudioDevices.hpp"
#include "audio/AudioEngine.hpp"
#include "audio/sampler/PcPitchedPort.hpp"
#include "audio/sampler/PcSamplerEngine.hpp"
#include "sequencer/PcSequencer.hpp"
#include <crosspad-mixer/AudioMixerEngine.hpp>
#include <crosspad-sampler/waveform/waveform_loader.hpp>
#include <crosspad/instrument/PitchedInstrument.hpp>
#include <crosspad/instrument/SampleBank.hpp>
#include <crosspad/sequencer/MetronomeNode.hpp>
#include <crosspad/live/StateFeed.hpp>
#include <crosspad/sequencer/PatternSequencer.hpp>
#include <crosspad/song/ISongEngine.hpp>
#endif

#include <cstdio>
#include <string>

using remote::Args;
using remote::Refused;
using remote::Reply;

namespace control = crosspad::control;

/* ── Kits ─────────────────────────────────────────────────────────────── */

static void (*s_kitLoader)(int) = nullptr;
static bool (*s_kitBusy)()      = nullptr;

void remote::set_kit_loader(void (*loader)(int), bool (*busy)()) {
    s_kitLoader = loader;
    s_kitBusy   = busy;
}

static void kit_list(const Args&, Reply& r) {
    auto* mgr = crosspad::getKitManager();
    if (!mgr) throw Refused("no kit manager");
    std::string kits;
    control::readKitList(*mgr, [&kits](const control::KitListRow& row) {
        if (row.id) kits += ",";
        kits += remote::controlJsonKitRow(row);
    });
    r.raw = remote::controlJsonKitList(mgr->getKitCount(), mgr->getCurrentKitId(), kits);
}

static void kit_status(const Args&, Reply& r) {
    r.raw = remote::controlJsonKitStatus(control::readKitStatus(s_kitBusy && s_kitBusy(), -1));
}

/// "started": not that the kit is playable yet, ask kit_status for that, as on
/// the device.
static void kit_load(const Args& a, Reply& r) {
    if (!s_kitLoader) throw Refused("no sampler installed");
    const int id = a.num("kit", -1);
    if (!control::kitIdLoadable(id)) throw Refused("kit index out of range");
    s_kitLoader(id);
    r["kit"]     = id;
    r["started"] = true;
}

/* ── Sound ────────────────────────────────────────────────────────────── */

/* Straight to the synth: on the event bus a note needs an app in front that
 * plays it. */
static crosspad::ISynthEngine& synth() {
    auto* engine = pc_platform_get_synth_engine();
    if (!engine) throw Refused("no synth engine");
    return *engine;
}
static void midi_note_on(const Args& a, Reply& r) {
    const int note = a.need("note", 0, 127);
    synth().noteOn((uint8_t)note, (uint8_t)a.num("velocity", 100));
    r["note"] = note;
}
static void midi_note_off(const Args& a, Reply& r) {
    const int note = a.need("note", 0, 127);
    synth().noteOff((uint8_t)note);
    r["note"] = note;
}

static void audio_level(const Args& a, Reply& r) {
    const int stream = a.num("stream");
    r.raw = remote::controlJsonAudioLevel(stream, control::readAudioLevel((uint8_t)stream));
}

#ifdef USE_AUDIO
/* The device picks of the audio sockets, by the position in the list. */
static void set_names(Reply& r, const std::vector<std::string>& names) {
    r["count"] = names.size();
    const JsonArray devices = r["devices"].to<JsonArray>();
    for (const auto& name : names) devices.add(name);
}
/// "connected": a device is live on the slot. Index 0 is "(None)", a
/// deliberate disconnect, and as ok as any.
static void pick_device(bool isOut, const Args& a, Reply& r) {
    const int slot = a.num("slot"), index = a.num("index", -1);
    if (slot < 0 || slot >= audio_devices::kSlots || index < 0) throw Refused("slot 0/1 and index >= 0 required");
    std::string name;
    r["slot"]      = slot;
    r["index"]     = index;
    r["connected"] = audio_devices::pickIndex(isOut, slot, index, name);
    r["name"]      = name;
}

static void mix_lvl(const Args&, Reply& r) {
    auto& mixer = getMixerEngine();
    std::string channels, outs;
    control::MixerTapLevel tap;
    control::readMixerLevels(mixer,
        [&](const control::MixerChannelLevel& row) {
            channels += (channels.empty() ? "" : ",") + remote::controlJsonMixChannel(row);
        },
        [&](const control::MixerOutputLevel& row) { outs += (outs.empty() ? "" : ",") + remote::controlJsonMixOutput(row); },
        [&](const control::MixerTapLevel& row) { tap = row; });
    r.raw = remote::controlJsonMixLevels(mixer.numOutputs(), channels, outs, tap);
}

static void pitched_status(const Args&, Reply& r) {
    auto& inst = crosspad_pc::pitched_port_instrument();
    control::PitchedStatus st;
    st.active = crosspad_pc::pitched_port_active();
    control::readPitchedBank(inst.bank(), st);
    control::readPitchedEngine(inst, st);
    r.raw = remote::controlJsonPitchedStatus(st);
}

static void wave_status(const Args&, Reply& r) {
    crosspad_sampler::WaveformLoaderStats loader;
    crosspad_sampler::waveform_loader_get_stats(&loader);
    control::WaveStatus st;
    control::setWaveLoader(st, loader, crosspad_sampler::waveform_loader_is_running());
    r.raw = remote::controlJsonWaveStatus(st);
}

/// The sample engine: peak and load_main are the most since the last read.
static void smpl_peak(const Args&, Reply& r) {
    const auto st = crosspad_pc::native_sampler_stats();
    r["peak"]          = st.peak;
    r["free"]          = st.freeSlots;
    r["active_voices"] = st.activeVoices;
    r["underrun"]      = st.underruns;
    r["dropped_notes"] = st.droppedNotes;
    r["load_main"]     = st.renderLoad;
}

/// Each pad's Loop state ('.' idle, 'q' waiting for the bar, 'P' playing, 'm'
/// muted), the launch counters and the bar clock.
static void smpl_loops(const Args&, Reply& r) {
    const auto loops = crosspad_pc::native_sampler_loops();
    r["pads"]     = std::string(loops.states);
    r["queued"]   = loops.queued;
    r["launched"] = loops.launched;
    r["clock"]    = loops.clockRunning;
    r["to_bar"]   = loops.framesToBar;
}

/// The board's SEQ PLAY / STOP / BPM: {action: play|stop|state, bpm?,
/// countin?}, answered with the clock as the sampler's Loop pads see it.
static void seq(const Args& a, Reply& r) {
    crosspad::PatternSequencer& sequencer = getSequencer();
    const std::string action = a.text("action", "state");
    if (const int bpm = a.num("bpm"); bpm > 0) sequencer.setClickBpm((float)bpm);
    if (const int countIn = a.num("countin", -1); countIn >= 0) sequencer.setCountIn(countIn != 0);
    if (action == "play") sequencer.playback();
    else if (action == "stop") sequencer.stop();
    else if (action != "state" && !action.empty()) throw Refused("unknown action");
    const crosspad::MetronomeNode& clock = getMetronome();
    r["running"] = clock.running();
    r["bpm"]     = clock.bpm();
    r["to_bar"]  = clock.framesToBar();
    r["line"]    = crosspad_pc::sequencer_report();
}
#endif

#ifdef USE_AUDIO
/// The engines as the apps see them (in a view of a CrossPad: that one's), and
/// a song to try them with. For scripts/live_check.py and card_check.py.
static void live(const Args& a, Reply& r) {
    auto* song = crosspad::getPlatformServices().songEngine;
    if (!song) throw Refused("no song engine");
    const std::string action = a.text("action", "state");
    bool ok = true;
    if (action == "demo") {
        {
            std::lock_guard<std::recursive_mutex> l(song->songMutex());
            crosspad::AudioSong& s = song->song();
            if (!s.addSeqTrack(0, crosspad::SeqSource::Kit, 0)) throw Refused("track 1 is taken");
            crosspad::SeqNote n;
            n.pad = 1;
            n.vel = 100;
            s.length = 8;
            s.putSeqTake(0, 0, crosspad::makeSeqPattern(1, {n}), song->framesPerBar());
            s.armed = -1;
        }
        song->commit();
    }
    else if (action == "play") ok = song->play(0);
    else if (action == "stop") song->stop();
    else if (action == "freeze") ok = song->freezeTrack(0);
    else if (action == "open") ok = song->requestOpen(a.text("name"));
    else if (action == "edit_kit" || action == "save_kit") {   // pad 1's volume, as its editor has it
        auto* mgr = crosspad::getKitManager();
        crosspad::KitInfo* kit = mgr ? mgr->getCurrentKit() : nullptr;
        if (!kit) throw Refused("no kit");
        if (action == "edit_kit") kit->pads[0].volume = a.num("volume", 50);
        else ok = mgr->saveKit(*kit);
        kit->pads[0].dirtyModified = action == "edit_kit";
    }
    else if (action == "hit") {                                // one more in the pattern, saved with the song
        ok = getSequencer().addEventTicks(0, (uint32_t)a.num("ticks"), (uint8_t)a.num("pad"), 100);
        getSequencer().markDirty();
    }
    else if (action != "state") throw Refused("unknown action");
    if (!ok) throw Refused("the engine refused");
    const crosspad::live::Transport t = crosspad::live::readTransport();
    r["pattern"]  = t.seqState;
    r["mode"]     = t.seqMode;
    r["scene"]    = t.scene;
    r["progress"] = t.progress;
    r["bpm"]      = t.bpm;
    r["playing"]  = t.playing;
    r["bars"]     = t.bars;
    r["song"]     = crosspad::live::readSong().name;
    r["kit"]      = crosspad::live::readKit(false, 0).path;
    r["edited"]   = crosspad::live::readKit(false, 0).edited;
    if (auto* mgr = crosspad::getKitManager(); mgr && mgr->getCurrentKit()) r["volume"] = mgr->getCurrentKit()->pads[0].volume;
    r["events"]   = getSequencer().eventCount(0);
    {
        std::lock_guard<std::recursive_mutex> l(song->songMutex());
        r["clips"] = song->song().tracks[0].clips.size();
    }
    r["songs"]    = song->projects().size();
    for (uint8_t i = 0; i < 8; ++i) r["freeze"][i] = (int)song->freezeState(i);
}
#endif

/* ── Settings ─────────────────────────────────────────────────────────── */

/// Every setting the port reads and writes: its group in settings_get, its
/// name, its field. settings_set takes "group.name", or the bare name of the
/// ones in display and system.
template <typename F>
static void each_setting(crosspad::CrosspadSettings& s, F&& f) {
    f("display", "lcd_brightness", s.LCDbrightness);
    f("display", "theme_color", s.themeColorIndex);
    f("display", "rgb_brightness", s.RGBbrightness);
    f("display", "perf_stats_flags", s.perfStatsFlags);
    f("keypad", "enable", s.keypad.enableKeypad);
    f("keypad", "note_off_release", s.keypad.noteOffOnRelease);
    f("keypad", "inactive_lights", s.keypad.inactiveLights);
    f("keypad", "lights_on_note_on", s.keypad.lightsOnNoteOn);
    f("keypad", "lights_on_note_off", s.keypad.lightsOnNoteOff);
    f("keypad", "upper_fn", s.keypad.upperRowFunctions);
    f("keypad", "eco_mode", s.keypad.ecoMode);
    f("keypad", "send_stm", s.keypad.send2STM);
    f("keypad", "send_ble", s.keypad.send2BLE);
    f("keypad", "send_usb", s.keypad.send2USB);
    f("keypad", "send_cc", s.keypad.sendCC);
    f("vibration", "enable", s.vibration.enable);
    f("vibration", "on_touch", s.vibration.enableVibrationOnTouch);
    f("vibration", "on_error", s.vibration.enableVibrationOnError);
    f("vibration", "audio_reactive", s.vibration.enableAudioToVibe);
    f("vibration", "in_min", s.vibration.inputMin);
    f("vibration", "in_max", s.vibration.inputMax);
    f("vibration", "out_min", s.vibration.outputMin);
    f("vibration", "out_max", s.vibration.outputMax);
    f("wireless", "wifi", s.wireless.enableWiFi);
    f("wireless", "ble", s.wireless.enableBLE);
    f("wireless", "osc", s.wireless.enableOSC);
    f("wireless", "osc_server", s.wireless.enableOSCServer);
    f("wireless", "udp", s.wireless.enableUDP);
    f("wireless", "tcp", s.wireless.enableTCP);
    f("wireless", "web_server", s.wireless.enableWebServer);
    f("master_fx", "mute", s.masterFX.mute);
    f("master_fx", "in_volume", s.masterFX.inVolume);
    f("master_fx", "out_volume", s.masterFX.outVolume);
    f("master_fx", "delay_bypass", s.masterFX.delay.bypass);
    f("master_fx", "reverb_bypass", s.masterFX.reverb.bypass);
    f("master_fx", "distortion_bypass", s.masterFX.distortion.bypass);
    f("master_fx", "chorus_bypass", s.masterFX.chorus.bypass);
    f("master_fx", "flanger_bypass", s.masterFX.flanger.bypass);
    f("system", "kit", s.Kit);
    f("system", "audio_engine", s.AudioEngineEnabled);
}

/// {category?}: one group, or all. The group master_fx is the category audio.
static void settings_get(const Args& a, Reply& r) {
    std::string want = a.text("category", "all");
    if (want == "audio") want = "master_fx";
    each_setting(*crosspad::CrosspadSettings::getInstance(), [&](const char* group, const char* name, auto& field) {
        if (want.empty() || want == "all" || want == group) r[group][name] = field;
    });
}

/// {key, value}, saved at once.
static void settings_set(const Args& a, Reply& r) {
    auto& settings = *crosspad::CrosspadSettings::getInstance();
    const std::string key = a.text("key");
    const int value = a.num("value", -9999);
    if (key.empty()) throw Refused("missing key");
    bool found = false;
    each_setting(settings, [&](const char* group, const char* name, auto& field) {
        const std::string g = group;
        if (key != (g == "display" || g == "system" ? name : g + "." + name)) return;
        using T = std::remove_reference_t<decltype(field)>;
        if constexpr (std::is_same_v<T, bool>) field = value != 0;
        else                                   field = static_cast<T>(value);
        found = true;
    });
    if (key == "launcher_style") {   // 0 icon grid, 1 list, 2 pad map; built on the way home
        if (value < 0 || value > (int)crosspad::LauncherStyle::Pads) throw Refused("launcher_style is 0..2");
        settings.launcherStyle = (crosspad::LauncherStyle)value;
        found = true;
    }
    if (!found) throw Refused("unknown key: " + key);
    pc_platform_save_settings();
    r["key"]   = key;
    r["value"] = value;
}

/* ── The simulator ────────────────────────────────────────────────────── */

/// "colors" are the pads' own colours, "strip" what the controller last
/// painted -- pressed, playing, a Loop pad dimmed -- which the emulator's pads
/// do not show.
static void led_state(const Args&, Reply& r) {
    r.raw = remote::controlJsonLedState(control::readLedState(crosspad::getPadLedController()));
    std::string strip;
    for (uint16_t i = 0; i < control::LedState::kPads; ++i) {
        const crosspad::RgbColor c = pc_get_led_color(i);
        char hex[12];
        snprintf(hex, sizeof(hex), "%s\"%02X%02X%02X\"", i ? "," : "", c.R, c.G, c.B);
        strip += hex;
    }
    r.raw.insert(r.raw.size() - 1, ",\"strip\":[" + strip + "]");
}

static void stats(const Args&, Reply& r) {
    static const char* const kCapabilities[] = {"Midi", "AudioOut", "AudioIn", "Synth", "Pads", "Leds", "Encoder",
                                                "Display", "Persistence", "Vibration", "WiFi", "Bluetooth", "Usb",
                                                "Imu", "Stm32", "Sequencer"};
    const uint32_t caps = (uint32_t)crosspad::getPlatformCapabilities();
    r["capabilities_raw"] = caps;
    const JsonArray names = r["capabilities"].to<JsonArray>();
    for (int i = 0; i < 16; ++i)
        if (caps & (1u << i)) names.add(kCapabilities[i]);

    auto& pads = crosspad::getPadManager();
    const JsonArray padList = r["pads"].to<JsonArray>();
    for (uint8_t i = 0; i < 16; ++i) {
        const auto color = pads.getPadColor(i);
        const JsonObject pad = padList.add<JsonObject>();
        pad["pressed"] = pads.isPadPressed(i);
        pad["playing"] = pads.isPadPlaying(i);
        pad["note"]    = pads.getPadNote(i);
        pad["channel"] = pads.getPadChannel(i);
        pad["r"] = color.R;
        pad["g"] = color.G;
        pad["b"] = color.B;
    }
    const std::string logic = pads.getActivePadLogic();
    r["active_pad_logic"] = logic.empty() ? std::string("none") : logic;
    const JsonArray logics = r["registered_pad_logics"].to<JsonArray>();
    for (const auto& name : pads.getRegisteredPadLogics()) logics.add(name);

    auto& registry = crosspad::AppRegistry::getInstance();
    r["app_count"] = registry.getAppCount();
    const JsonArray apps = r["apps"].to<JsonArray>();
    for (size_t i = 0; i < registry.getAppCount(); ++i) apps.add(std::string(registry.getApps()[i].name));

    const auto heap = crosspad_gui::getGuiPlatform().getHeapStats();
    r["heap"]["sram_free"]   = heap.sram_free;
    r["heap"]["sram_total"]  = heap.sram_total;
    r["heap"]["psram_free"]  = heap.psram_free;
    r["heap"]["psram_total"] = heap.psram_total;

    const auto& settings = *crosspad::CrosspadSettings::getInstance();
    r["settings"]["lcd_brightness"]   = settings.LCDbrightness;
    r["settings"]["rgb_brightness"]   = settings.RGBbrightness;
    r["settings"]["theme_color"]      = settings.themeColorIndex;
    r["settings"]["audio_engine"]     = settings.AudioEngineEnabled;
    r["settings"]["kit"]              = settings.Kit;
    r["settings"]["perf_stats_flags"] = settings.perfStatsFlags;

#ifdef USE_AUDIO
    // What a block takes to render, and what the way to each output adds
    // before the driver or the sound server has it.
    const auto& module = audio_engine::module();
    const uint32_t passes = module.diagCycles_.load();
    r["audio"]["rate"]       = module.getConfig().sampleRate;
    r["audio"]["frames"]     = module.getConfig().frameCount;
    r["audio"]["blocks"]     = passes;
    r["audio"]["render_us"]  = passes ? module.diagProcessUsSum_.load() / passes : 0;
    r["audio"]["missed"]     = module.missedBlocks();
    r["audio"]["late_notes"] = crosspad::NoteQueue::late();
    for (int slot = 0; slot < audio_devices::kSlots; ++slot)
        r["audio"]["out_ms"][slot] = audio_devices::output(slot).isOpen()
                                         ? audio_devices::output(slot).getBridgeLatencyMs() : 0.0f;
#endif
}

static void citest_run(const Args&, Reply&) {
    if (citest::isRunning()) throw Refused("already running");
    if (!citest::start()) throw Refused("failed to start");
}

static void citest_status(const Args&, Reply& r) {
    static const char* const kResults[] = {"pending", "running", "pass", "fail"};
    int counts[4] = {};
    r["running"] = citest::isRunning();
    const JsonArray stages = r["stages"].to<JsonArray>();
    for (size_t i = 0; i < citest::stageCount(); ++i) {
        const char *name = "", *detail = "";
        citest::Result result = citest::Result::Pending;
        if (!citest::stageAt(i, name, result, detail)) continue;
        const int at = result == citest::Result::Running ? 1
                     : result == citest::Result::Pass    ? 2
                     : result == citest::Result::Fail    ? 3 : 0;
        ++counts[at];
        const JsonObject stage = stages.add<JsonObject>();
        stage["name"]   = std::string(name);
        stage["result"] = kResults[at];
        stage["detail"] = std::string(detail);
    }
    r["pass"] = counts[2];
    r["fail"] = counts[3];
}

remote::Verbs remote::engineVerbs() {
    static const Verb kVerbs[] = {
        {"kit_list", kit_list},
        {"kit_status", kit_status},
        {"kit_load", kit_load},
        {"midi_note_on", midi_note_on, true},
        {"midi_note_off", midi_note_off, true},
        {"audio_level", audio_level},
#ifdef USE_AUDIO
        {"audio_out_list", [](const Args&, Reply& r) { set_names(r, audio_devices::list().out); }, true},
        {"audio_in_list", [](const Args&, Reply& r) { set_names(r, audio_devices::list().in); }, true},
        {"audio_out_set", [](const Args& a, Reply& r) { pick_device(true, a, r); }, true},
        {"audio_in_set", [](const Args& a, Reply& r) { pick_device(false, a, r); }, true},
        {"mix_lvl", mix_lvl},
        {"pitched_status", pitched_status},
        {"wave_status", wave_status},
        {"smpl_peak", smpl_peak},
        {"smpl_loops", smpl_loops},
        {"seq", seq},
        {"live", live},
#endif
        {"settings_get", settings_get},
        {"settings_set", settings_set},
        {"led_state", led_state},
        {"stats", stats},
        {"citest_run", citest_run},
        {"citest_status", citest_status},
    };
    return {kVerbs, sizeof(kVerbs) / sizeof(kVerbs[0])};
}
