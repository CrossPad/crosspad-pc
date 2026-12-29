// The sequencer on PC, wired the way the board wires it (CrosspadPlatform.cpp
// in platform-idf): the metronome is a mixer channel and the pattern's clock,
// the pattern plays through handlePadPress() as the sequencer, and the
// portable controller is what the apps see.

#include "PcSequencer.hpp"

#include "crosspad-mixer/AudioMixerEngine.hpp"
#include "crosspad/audio/NoteTime.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/live/LiveSequencer.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/sequencer/MetronomeNode.hpp"
#include "crosspad/sequencer/PatternSequencer.hpp"
#include "crosspad/sequencer/SequenceStore.hpp"
#include "crosspad/sequencer/SequencerController.hpp"
#include "crosspad/song/SongScenes.hpp"
#include "crosspad/transport/SequencerTransport.hpp"
#include "crosspad-gui/components/mode_overlay.h"
#include "pc_stubs/pc_platform.h"
#include "twin/Follow.hpp"

#include "freertos/task.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

namespace {

crosspad::MetronomeNode s_metronome;
crosspad::PatternSequencer s_sequencer;
crosspad::SequencerController s_controller;
/// A view of a CrossPad: that one's transport, over this one's scenes.
crosspad::live::LiveSequencer s_live(s_sequencer, crosspad::live::boardModel());

/// While a pattern or a count-in runs, well inside the metronome's lead, so
/// each hit is named before its frame is rendered; idle it only decides how
/// soon a transport start is noticed.
constexpr uint32_t kPollLiveMs = 2;
constexpr uint32_t kPollIdleMs = 20;
constexpr uint32_t kStoreSweepMs = 500;

void poll_task(void*)
{
    for (;;) {
        s_metronome.setLead(crosspad::RenderClock::main().leadFrames());
        s_sequencer.poll();
        const auto st = s_sequencer.state();
        const bool live = st == crosspad::SequencerState::Running ||
                          st == crosspad::SequencerState::PreBeat;
        vTaskDelay(pdMS_TO_TICKS(live ? kPollLiveMs : kPollIdleMs));
    }
}

void scenes_log(bool warning, const char* msg)
{
    std::printf("[seq_store]%s %s\n", warning ? " warning:" : "", msg);
}

/// The pattern on the pads.
void play_pad(uint8_t pad, uint8_t vel, bool on)
{
    auto& pads = crosspad::getPadManager();
    if (on) pads.handlePadPress(pad, vel, crosspad::EventSource::SequencerCallback);
    else    pads.handlePadRelease(pad, crosspad::EventSource::SequencerCallback);
}

/// The scenes as the open song's (core's SongScenes), as on the board.
crosspad::SongScenes s_scenes(s_sequencer, scenes_log);

/// Sweep while a card is in: the open song's scenes come in, changes go out.
void store_task(void*)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(kStoreSweepMs));
        const std::string root = pc_platform_get_sdcard_path();
        if (root.empty()) continue;
        s_scenes.sweep(root);
    }
}

} // namespace

crosspad::MetronomeNode& getMetronome() { return s_metronome; }
crosspad::PatternSequencer& getSequencer() { return s_sequencer; }

namespace crosspad_pc {

void sequencer_follow(uint32_t nowMs) { s_live.follow(s_controller, nowMs); }

uint32_t sequencer_edits()
{
    uint32_t n = 0;
    for (uint8_t s = 0; s < s_sequencer.sceneCount(); ++s) n = n * 31 + s_sequencer.eventCount(s) * 8 + s_sequencer.sceneBars(s);
    return n;
}

void sequencer_reread() { s_scenes.reread(); }

bool sequencer_as_on_card()
{
    const std::string file = s_scenes.currentFile();
    if (file.empty()) return true;
    static crosspad::MetronomeNode clock;
    static crosspad::PatternSequencer card;
    static const bool ready = [] { clock.onPrepare(256, 48000); card.attach(&clock); return true; }();
    (void)ready;
    if (!crosspad::SequenceStore::load(card, file)) return true;
    const std::string dir = pc_platform_resolve_profile_dir();
    auto text = [&](const crosspad::PatternSequencer& s) {
        const std::string path = dir + "/compare_scenes.json";
        std::stringstream out;
        if (crosspad::SequenceStore::save(s, path)) out << std::ifstream(std::filesystem::u8path(path), std::ios::binary).rdbuf();
        return out.str();
    };
    return text(s_sequencer) == text(card);
}

void sequencer_kit_changed(const std::string& kitJsonPath) { s_scenes.kitChanged(kitJsonPath); }

std::string sequencer_report()
{
    auto& sq = s_sequencer;
    std::string bars, ev;
    for (uint8_t s = 0; s < crosspad::PatternSequencer::kNumSequences; ++s) {
        const char* sep = s ? "/" : "";
        bars += sep + std::to_string(sq.sceneBars(s));
        ev += sep + std::to_string(sq.eventCount(s));
    }
    char head[192];
    std::snprintf(head, sizeof(head), "SEQ: mode=%u state=%u scenes=%u scene=%u>%u bars=",
                  (unsigned)sq.mode(), (unsigned)sq.state(), (unsigned)sq.sceneCount(),
                  (unsigned)sq.activeScene(), (unsigned)sq.pendingScene());
    char tail[160];
    std::snprintf(tail, sizeof(tail), " bpm=%.1f quant=%u pos=%.3f dirty=%d erase=%d countin=%d file=",
                  sq.getClickBpm(), (unsigned)sq.quantization(), (double)sq.progress(),
                  sq.dirty() ? 1 : 0, sq.erasing() ? 1 : 0, sq.countIn() ? 1 : 0);
    return std::string(head) + bars + " ev=" + ev + tail + s_scenes.currentFile();
}

} // namespace crosspad_pc

namespace crosspad_pc {

void sequencer_init(AudioMixerEngine& mixer, uint8_t audibleOutputs)
{
    /* A reference for playing, not part of a take: never the capture bus. */
    const auto ch = mixer.addChannel(&s_metronome, "Click");
    if (ch != kMixerInvalidChannelId) {
        for (uint8_t o = 0; o < audibleOutputs; ++o) mixer.setRouteEnabled(ch, o, true);
    }
    s_sequencer.attach(&s_metronome);
    s_sequencer.setSink([](void*, uint8_t pad, uint8_t vel, bool on) { play_pad(pad, vel, on); }, nullptr);
    s_live.setSink(play_pad);
    /* A played pad is recorded; the pattern's own playback is not, or every
     * loop would re-record itself. The board stamps at each input; here the
     * pads have more ways in (mouse grid, keyboard, MIDI, remote), so the
     * pad manager's input tap stamps them all. */
    crosspad::getPadManager().setInputTap([](void*, uint8_t pad, uint8_t vel) {
        /* A hit on the MODE map picks an app and plays nothing (the board's
         * tap, midiCallbacks.cpp). */
        if (crosspad_gui::mode_overlay_is_open()) return;
        static std::mutex one;   // a thread per way in; the sequencer's ring takes one writer
        std::lock_guard<std::mutex> lock(one);
        if (crosspad::live::boardModel().live()) s_live.played(pad, vel);
        else                                     s_sequencer.noteIn(pad, vel);
    }, nullptr);
    s_controller.setSeqLength(crosspad::SequencerLimits::MAX_SEQ_LENGTH);
    crosspad::ISequencerEngine& engine = twin_view::active() ? static_cast<crosspad::ISequencerEngine&>(s_live)
                                                             : s_sequencer;
    s_controller.init(engine);
    s_sequencer.setController(&s_controller);
    crosspad::getPlatformServices().sequencer = &s_controller;
    crosspad::getPlatformServices().sequencerEngine = &engine;
    /* The pattern is the transport's home, as on the board: it holds it until
     * an app takes it and gets it back when that app is left stopped. */
    crosspad::transportSetHome(crosspad::sequencerTransport());
    xTaskCreate(poll_task, "seq_poll", 0, nullptr, 1, nullptr);
    xTaskCreate(store_task, "seq_store", 0, nullptr, 1, nullptr);
}

} // namespace crosspad_pc
