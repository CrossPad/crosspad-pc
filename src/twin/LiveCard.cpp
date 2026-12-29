/**
 * @file LiveCard.cpp
 * @brief See LiveCard.hpp.
 */
#include "twin/LiveCard.hpp"
#include "twin/Lockstep.hpp"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <vector>

#include "crosspad_app.hpp"
#include "twin/CardMirror.hpp"
#ifdef USE_AUDIO
#include "audio/sampler/PcSamplerPort.hpp"
#include "sequencer/PcSequencer.hpp"
#include "crosspad-sampler/logic/kit_gate.hpp"
#include "song/PcSongEnginePort.hpp"
#endif
#include "crosspad/kit/KitFolders.hpp"
#include "crosspad/live/BoardModel.hpp"
#include "crosspad/live/StateFeed.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/sequencer/SequenceStore.hpp"
#include "crosspad/song/ISongEngine.hpp"
#include "pc_stubs/pc_platform.h"

namespace live_card {
namespace {

namespace live = crosspad::live;

constexpr uint32_t kEveryMs = 100;
/* An edit made since the CrossPad saved is here and not in its file yet: a
 * difference is acted on once no more edits come, or it has stayed for long. */
constexpr uint32_t kQuietMs = 700, kLongMs = 4000;
constexpr uint32_t kWavesMs = 1500;            // samples coming in: shown now and then on the way
constexpr uint32_t kEditedMs = 600, kDraftMs = 3000;
constexpr uint8_t  kRecording = (uint8_t)crosspad::SequencerMode::Record;   // and above
constexpr uint32_t kListsMs = 500, kRescanMs = 3000;

bool ends(const std::string& s, const char* with)
{
    const size_t n = std::char_traits<char>::length(with);
    return s.size() >= n && s.compare(s.size() - n, n, with) == 0;
}
bool in(const std::string& path, const std::string& folder)
{
    return !folder.empty() && path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && path[folder.size()] == '/';
}
std::string folderOf(const std::string& path)
{
    const size_t at = path.find_last_of('/');
    return at == std::string::npos ? std::string() : path.substr(0, at);
}

/// Something of the card that differs from what is here, until it is the same.
struct Differs {
    bool     since = false;                    ///< there is a new file to compare with
    uint32_t at = 0, editAt = 0;
    uint32_t edits = 0;
    void now(uint32_t ms) { if (!since) { since = true; at = editAt = ms; } }
    /// Whether to act; @p count moves with every edit here.
    bool due(uint32_t ms, uint32_t count)
    {
        if (count != edits) { edits = count; editAt = ms; }
        return ms - editAt >= kQuietMs || ms - at >= kLongMs;
    }
};

struct State {
    bool kitFile = false, kitWaves = false, draft = false, draftAsked = false, clips = false, projects = false, elements = false, rescan = false;
    uint32_t wavesAt = 0, listsAt = 0, rescanAt = 0, askedAt = 0, apartAt = 0;
    bool apart = false;
    Differs song, scenes;
    std::string syncing, progress;
    bool copied = false;
    bool told = false;                 // ... for the first time: twin::reopen()
};
State s;
uint32_t s_nextAt = 0;

#ifdef USE_AUDIO
void sort(const twin::CardMirror::Change& c, const std::string& kitFolder, const std::vector<std::string>& samples,
          const std::string& songFolder, uint32_t now)
{
    const std::string& p = c.path;
    if (p == live::kDraft) { s.draft = !c.removed && s.draftAsked; return; }    // else one from an earlier view: old edits
    if (c.same) return;
    const bool isKit = std::any_of(std::begin(crosspad::KitFolders::kAll), std::end(crosspad::KitFolders::kAll),
                                   [&](const char* f) { return crosspad::KitFolders::in(p, f); });
    if (isKit && c.removed) crosspad_pc::sampler_port_kit_gone(ends(p, "/kit.json") ? p : p + "/kit.json");
    if (isKit && !c.removed && ends(p, "/kit.json") && !crosspad_pc::sampler_port_kit_came(p)) s.rescan = true;
    if (in(p, kitFolder) || std::find(samples.begin(), samples.end(), p) != samples.end()) {
        if (ends(p, "/kit.json")) s.kitFile = true;
        else { if (!s.kitWaves) s.wavesAt = now; s.kitWaves = true; }
    }
    if (p.compare(0, 7, "/SONGS/") != 0) return;
    if (p.compare(0, 17, "/SONGS/.elements/") == 0) s.elements = true;
    else if (c.removed || ends(p, "/song.json") || p.find('/', 7) == std::string::npos) s.projects = true;
    if (!in(p, songFolder)) return;
    const std::string rest = p.substr(songFolder.size() + 1);
    if (rest == "song.json") s.song.now(now);
    else if (rest == crosspad::SequenceStore::fileName()) s.scenes.now(now);
    else s.clips = true;
}

/// Edits of the kit that one side has and the other has not: a view that began in the middle of them,
/// or a save or a discard that it did not see.
void followEdits(uint32_t now, bool kitHere, const std::function<void()>& askDraft)
{
    const live::Kit there = live::boardModel().kit(), here = live::readKit(false, 0);
    const bool apart = !there.loading && kitHere && there.path == here.path && !here.path.empty() && there.edited != here.edited;
    if (!apart) { s.apart = false; return; }
    if (!s.apart) { s.apart = true; s.apartAt = now; s.askedAt = now - kDraftMs; }
    if (now - s.apartAt < kEditedMs) return;
    if (!there.edited) s.kitFile = true;
    else if (now - s.askedAt >= kDraftMs) { s.askedAt = now; s.draftAsked = true; askDraft(); }
}
#endif

} // namespace

void mount(const std::string& folder)
{
    s = {};
    crosspad_app_mount_card(folder);
#ifdef USE_AUDIO
    crosspad_pc::song_engine_reopen();         // a song of the same name was open from another card
#endif
}
std::string syncing() { return s.syncing; }
std::string progress() { return s.progress; }
bool copied() { return s.copied; }

void poll(uint32_t now, twin::CardMirror& mirror, const std::function<void()>& askDraft)
{
    if ((int32_t)(now - s_nextAt) < 0) return;
    s_nextAt = now + kEveryMs;
#ifdef USE_AUDIO
    const live::BoardModel& board = live::boardModel();
    const live::Kit kit = board.kit();
    const std::string root = pc_platform_get_sdcard_path();
    const std::string kitFolder = folderOf(kit.path);
    auto* song = crosspad::getPlatformServices().songEngine;
    const std::string songName = board.song().name;
    const std::string songFolder = songName.empty() ? "" : "/SONGS/" + songName;

    /* What is open: the kit, the song, and what these take from elsewhere. */
    const std::vector<std::string> samples = crosspad_pc::sampler_port_samples_elsewhere();
    std::vector<std::string> want;
    auto wanted = [&](const std::string& p) { if (!p.empty() && std::find(want.begin(), want.end(), p) == want.end()) want.push_back(p); };
    wanted(kitFolder);
    for (const std::string& p : samples) wanted(p);
    wanted(songFolder);
    uint32_t edits = 0;
    if (song) {
        std::unique_lock<std::recursive_mutex> l(song->songMutex(), std::try_to_lock);
        if (l.owns_lock()) for (const auto& t : song->song().tracks) wanted(folderOf(t.kit));
        edits = song->undoSteps() * 31 + song->redoSteps();
    }
    mirror.setBusy(board.transport().running());
    const bool kitHere = mirror.here(kitFolder);
    const bool wavesHere = kitHere && std::all_of(samples.begin(), samples.end(), [&](const auto& p) { return mirror.here(p); });
    mirror.want(std::move(want));

    for (const auto& c : mirror.take()) sort(c, kitFolder, samples, songFolder, now);

    // The kit list: one that has no room for more is read anew, once the small files are here.
    const auto st = mirror.status();
    if (s.rescan && st.listed && now - s.rescanAt >= kRescanMs) {
        s.rescan = false;
        s.rescanAt = now;
        crosspad_pc::sampler_port_set_sdcard(root);
    }
    // The current kit.
    followEdits(now, kitHere, askDraft);
    const bool waves = s.kitWaves && (wavesHere || now - s.wavesAt >= kWavesMs);
    if ((s.kitFile || waves) && crosspad_pc::sampler_port_refresh_kit(waves)) {
        s.kitFile = false;
        if (waves) s.kitWaves = false;
    }
    if (s.draft && crosspad_pc::sampler_port_take_draft()) s.draft = false;

    // The open song and its patterns.
    if (s.song.since && song && song->openState() != crosspad::SongOpState::Busy && s.song.due(now, edits)) {
        if (!crosspad_pc::song_engine_as_on_card()) {
            printf("[live] the song is read again: the CrossPad saved another one\n");
            crosspad_pc::song_engine_reopen();
        }
        s.song.since = false;
    }
    if (s.scenes.since && board.transport().seqMode < kRecording && s.scenes.due(now, crosspad_pc::sequencer_edits())) {
        if (!crosspad_pc::sequencer_as_on_card()) crosspad_pc::sequencer_reread();
        s.scenes.since = false;
    }
    if (song && now - s.listsAt >= kListsMs && (s.clips || s.projects || s.elements)) {
        s.listsAt = now;
        if (s.clips) { song->clipsCame(); song->requestClips(); }
        if (s.projects) song->requestProjects();
        if (s.elements) song->requestElements();
        s.clips = s.projects = s.elements = false;
    }

    /* The kit list has the songs too, and marks the open one: painted before either came. */
    static std::string shownSong;
    static uint32_t shownList = 0;
    if (song) {
        std::string open;
        {
            std::lock_guard<std::recursive_mutex> l(song->songMutex());
            if (song->openState() == crosspad::SongOpState::Ready) open = song->song().dir;
        }
        if (const uint32_t list = song->listGeneration(); open != shownSong || list != shownList) {
            shownSong = open;
            shownList = list;
            crosspad_sampler::kit_gate_refresh_if_open(nullptr);
        }
    }

    s.copied = st.listed && !st.wantedMissing;
    /* An app opened before the card was here read an empty one. */
    if (s.copied && !s.told && song && song->openState() != crosspad::SongOpState::Busy && !s.rescan) {
        s.told = true;
        twin::reopen();
    }
    s.syncing.clear();
    if (st.wantedMissing) {
        const std::string what = kitHere || kit.name.empty() ? songName : kit.name;
        s.syncing = "Syncing " + what + ": " + std::to_string(st.wanted - st.wantedMissing) + " of " + std::to_string(st.wanted);
    } else if (!st.listed && !(kitHere || kitFolder.empty())) {
        s.syncing = "Reading the CrossPad's card";
    }
    s.progress = !st.listed || !st.missing ? "" : st.full ? "no room on this computer for the card" : "card: " + std::to_string(st.files - st.missing) + " of " + std::to_string(st.files) + " files";
#else
    (void)mirror; (void)askDraft;
#endif
}

} // namespace live_card
