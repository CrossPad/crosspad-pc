// SPDX-License-Identifier: GPL-3.0-or-later

#include "PcSamplerEngine.hpp"
#include "PcKitLoad.hpp"

#include <crosspad/audio/IAudioNode.hpp>
#include <crosspad/audio/NoteQueue.hpp>
#include <crosspad/audio/ScopeTap.hpp>
#include <crosspad/audio/WavLayout.hpp>
#include <crosspad/kit/IKitManager.hpp>
#include <crosspad/kit/KitInfo.hpp>
#include <crosspad/platform/PlatformServices.hpp>
#include <crosspad/pad/PadLedController.hpp>
#include <crosspad/sampler/BlockPool.hpp>
#include <crosspad/sampler/KitTake.hpp>
#include <crosspad/sampler/SampleStore.hpp>
#include <crosspad/sampler/SamplerEngine.hpp>
#include <crosspad/sampler/SamplerKit.hpp>
#include <crosspad/sequencer/MetronomeNode.hpp>

#include <crosspad-sampler/ui/sampler_panel.hpp>

#include "freertos/task.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace crosspad_pc {
namespace {

using crosspad::BlockPool;
using crosspad::HeadPlan;
using crosspad::IKitManager;
using crosspad::KitInfo;
using crosspad::KitPad;
using crosspad::PadMode;
using crosspad::SampleDesc;
using crosspad::SamplerEngine;
using crosspad::SamplerKit;
using crosspad::SampleStore;
using crosspad::TakeLayer;
using crosspad::TakePad;
using crosspad::TakePadSpec;
using crosspad::TakeSpec;

using kit_load::PcSampleSource;
using kit_load::heap_alloc;
using kit_load::heap_free;
using kit_load::kBlockBytes;
using kit_load::kHeadBytes;
using kit_load::kHeadsBudget;
using kit_load::kMaxPages;
using kit_load::kPageBytes;
using kit_load::kPanCentre;
using kit_load::kStreamBlocks;
using kit_load::wait_for;

using Clock = std::chrono::steady_clock;

uint32_t now_us() {
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count());
}

constexpr uint32_t kPreviewBlocks = crosspad::StreamWindow::kDefaultBlocks;

/* The streaming pass runs once a millisecond, the board's audio_bg rate --
 * what kPreviewPrimeMaxPasses and the ring's lookahead are sized for. */
constexpr uint32_t kIoPeriodMs      = 1;
/* With nothing sounding: a note plays its resident head, 93 ms and more,
 * before it needs the first pass. */
constexpr uint32_t kIoRestPeriodMs  = 10;
/* How often a sample the last kit no longer names is looked at again. */
constexpr uint32_t kRetirePollMs    = 50;

/* Bounds on a teardown's waits: the fades, one render call in flight, a
 * streaming pass to leave. Each is a wait for another thread, never a spin. */
constexpr auto kFadeWait       = std::chrono::milliseconds(100);
constexpr auto kRenderBarrier  = std::chrono::milliseconds(20);
constexpr auto kQuiesceWait    = std::chrono::milliseconds(500);
constexpr auto kQuiescePoll    = std::chrono::milliseconds(1);
constexpr auto kFadePoll       = std::chrono::milliseconds(5);

/* Peak per bin is read through this many frames at a time. */
constexpr uint32_t kWaveChunkFrames = 1024;

/* Volume 100 is unity in a kit; what an audition asked at 0 plays at. */
constexpr int kUnityVolume = 100;
constexpr int kMaxSemitones = 24;

/* The audition's: one file outside the kit, described and read on the
 * streaming thread only. */
class PcPreviewSource : public crosspad::ISampleSource {
public:
    bool describe(const char* path, SampleDesc& out) override {
        if (!PcSampleSource::parse(path, entry_)) { path_.clear(); return false; }
        path_ = path;
        out.frames = entry_.frames;
        out.sampleRate = entry_.rate;
        out.channels = entry_.channels;
        out.bits = 16;
        return true;
    }

    uint32_t read(const char* path, uint32_t first, uint32_t frames, int16_t* dst) override {
        if (path_ != path) return 0;
        return PcSampleSource::readEntry(path, entry_, first, frames, dst);
    }

private:
    std::string path_;
    PcSampleSource::Entry entry_;
};

// ── Voice reports, off the render thread ────────────────────────────────

/* The engine reports a voice's start and end from the render. Nothing there
 * may paint an LED or touch the GUI's bookkeeping, so the reports queue here
 * (one producer, the render; one consumer, the streaming thread) and are
 * handed on from there -- the board's render records, its pad_anim paints. */
struct VoiceReport {
    enum Kind : uint8_t { End, Start, Struck };
    uint8_t pad;
    uint8_t layer;   ///< Struck: the note's key
    Kind    kind;
};

class VoiceReports {
public:
    void push(const VoiceReport& r) {
        const uint32_t w = w_.load(std::memory_order_relaxed);
        if (w - r_.load(std::memory_order_acquire) >= kSize) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ring_[w % kSize] = r;
        w_.store(w + 1, std::memory_order_release);
    }

    template <class F>
    void drain(F&& f) {
        uint32_t r = r_.load(std::memory_order_relaxed);
        const uint32_t w = w_.load(std::memory_order_acquire);
        for (; r != w; ++r) f(ring_[r % kSize]);
        r_.store(r, std::memory_order_release);
    }

private:
    static constexpr uint32_t kSize = 256;
    VoiceReport ring_[kSize] = {};
    std::atomic<uint32_t> w_{0}, r_{0}, dropped_{0};
};

// ── The node ────────────────────────────────────────────────────────────

/* The mixer's "Sampler" channel: the kit's voices, and the audition -- which
 * on the board has a "Preview" channel of its own; here it shares this one,
 * as the simulator's auditions always have. */
class NativeSamplerNode : public crosspad::IAudioNode {
public:
    NativeSamplerNode() { scope.setEnabled(false); }

    const char* name() const override { return "Sampler"; }
    bool isGenerator() const override { return true; }

    void onPrepare(uint32_t maxFrames, uint32_t sampleRate) override {
        engine.onPrepare(maxFrames, sampleRate);
        scope.setSampleRate(sampleRate);
        rate.store(sampleRate, std::memory_order_relaxed);
    }

    void onSampleRateChange(uint32_t sampleRate) override {
        scope.setSampleRate(sampleRate);
        rate.store(sampleRate, std::memory_order_relaxed);
    }

    static constexpr uint32_t kScopeChunk = 32;

    void mix(float* out, uint32_t frames) override {
        const uint32_t t0 = now_us();
        const bool sounds = active.load(std::memory_order_acquire);
        notes.render(crosspad::RenderClock::main().blockAt(), frames,
            [&](uint32_t from, uint32_t n) {
                within.store(from, std::memory_order_relaxed);
                if (sounds) engine.mix(out + static_cast<size_t>(from) * 2, n);
                within.store(from + n, std::memory_order_relaxed);
            },
            [&](const crosspad::NoteEvent& e) {
                if (!sounds) return;
                play(e);
                if (e.op != Off && e.op != Stop) reports.push({e.pad, e.key, VoiceReport::Struck});
            });
        within.store(0, std::memory_order_relaxed);
        if (engine.previewState() != 0) engine.mixPreview(out, frames);
        const uint32_t dt = now_us() - t0;

        const uint32_t sr = rate.load(std::memory_order_relaxed);
        if (sr && frames) {
            const float load = static_cast<float>(dt) * sr / (static_cast<float>(frames) * 1.0e6f);
            if (load > renderLoad.load(std::memory_order_relaxed)) {
                renderLoad.store(load, std::memory_order_relaxed);
            }
        }

        /* The mixer hands every channel a cleared buffer, so this is the
         * engine's own output: what smpl_peak and the scope report. */
        float m = 0.0f;
        for (uint32_t i = 0; i < frames * 2; ++i) {
            const float a = out[i] < 0.0f ? -out[i] : out[i];
            if (a > m) m = a;
        }
        if (m > peak.load(std::memory_order_relaxed)) peak.store(m, std::memory_order_relaxed);

        if (!scope.enabled()) return;
        float mono[kScopeChunk];
        uint32_t n = 0;
        for (uint32_t i = 0; i < frames; ++i) {
            mono[n++] = (out[i * 2] + out[i * 2 + 1]) * 0.5f;
            if (n == kScopeChunk) { scope.write(mono, n); n = 0; }
        }
        if (n) scope.write(mono, n);
    }

    enum Op : uint8_t { On, Fire, Off, Stop };

    /// The note at its frame; at once when the queue is full.
    void give(Op op, uint8_t pad, uint8_t velocity, int8_t transpose, uint8_t key, uint8_t touch = 0) {
        if (!active.load(std::memory_order_acquire)) return;
        crosspad::NoteEvent e;
        e.at = crosspad::NoteTime::frame();
        e.op = op;
        e.note = touch;
        e.velocity = velocity;
        e.pad = pad;
        e.key = key;
        e.transpose = transpose;
        if (!notes.push(e, pad)) play(e);
    }

    void play(const crosspad::NoteEvent& e) {
        switch (e.op) {
        case Fire: if (engine.fire(e.note, e.pad, e.velocity, e.transpose, e.key)) break; [[fallthrough]];
        case On:   engine.noteOn(e.pad, e.velocity, e.transpose, e.key); break;
        case Off:  engine.noteOff(e.pad, e.key); break;
        case Stop: engine.stopPad(e.pad); break;
        }
    }

    SamplerEngine engine;
    crosspad::NoteQueue notes;
    VoiceReports reports;
    std::atomic<uint32_t> within{0};   ///< render: frames of this block the engine has mixed
    crosspad::ScopeTap scope;
    std::atomic<bool> active{false};
    std::atomic<uint32_t> rate{0};
    std::atomic<float> peak{0.0f};
    std::atomic<float> renderLoad{0.0f};
};

// ── State ───────────────────────────────────────────────────────────────

/* Allocated once and never destroyed: the streaming thread runs for the
 * life of the process, and static destructors at exit would free the store
 * and the pool under it. */
struct State {
    NativeSamplerNode node;
    PcSampleSource    source;
    PcPreviewSource   previewSource;
    BlockPool         pool;
    SampleStore       store;
    SamplerKit        kit;
    SamplerEngine::Params params;

    /* Every loader-side change to the store, the pool and the kit: the kit
     * loader's worker, the pad editor, a release. Recursive: a swap that
     * finds no kit held takes one first. */
    std::recursive_mutex loader;

    uint32_t headBytes = 0;
    uint64_t retired = 0;   ///< store slots no pad names, each waiting for its last voice
    std::atomic<int> kitId{-1};
    int takeFailed = -1;    ///< the kit manager's id of a kit no sample of which could be read

    bool started = false;
};

State& st() {
    static State* s = new State();
    return *s;
}


uint16_t slots_incomplete() {
    const auto s = st().store.stats();
    return static_cast<uint16_t>(s.slots - s.completeSlots);
}

uint16_t build_pad(const char* kitPath, const TakePad& tp, const TakeLayer* layers, uint8_t p,
                   uint32_t headBytes, KitPad& kp) {
    return kit_load::build_pad(st().source, st().store, kitPath, tp, layers, p, headBytes, kp);
}

uint32_t plan_heads(const char* kitPath, const TakePad* pads, const TakeLayer* layers) {
    return kit_load::plan_heads(st().source, kitPath, pads, layers);
}

// ── Teardown ────────────────────────────────────────────────────────────

/* The audition's ring is pool blocks, so it is back before the pool's pages
 * go: its fade is the render's, and one the render never played is ended
 * from here once no streaming pass is in it. */
void preview_stop_wait() {
    SamplerEngine& e = st().node.engine;
    if (!e.previewBusy()) return;
    e.previewStop();
    if (wait_for([&] { e.serviceIo(); return !e.previewBusy(); }, kFadeWait, kFadePoll)) return;
    wait_for([&] { return e.ioIdle(); }, kQuiesceWait, kQuiescePoll);
    if (wait_for([&] { return e.previewAbandon(); }, kQuiesceWait, kQuiescePoll)) {
        std::printf("[sampler] audition abandoned: the render never faded it\n");
    }
}

/* Every streaming pass out of the voices and every voice ended, before the
 * store's heads or the pool's pages go. False when a pass still held the
 * voices at the bound: the pool's pages are then forgotten, not freed. */
bool io_quiesce() {
    SamplerEngine& e = st().node.engine;
    wait_for([&] { return e.serviceIo(); }, kQuiesceWait, kQuiescePoll);
    const bool stuck = e.anySounding();
    const bool done = wait_for([&] { return e.abandonVoices(); }, kQuiesceWait, kQuiescePoll);
    if (!done) {
        std::printf("[sampler] io quiesce: a streaming pass held the voices; going on\n");
    } else if (stuck) {
        std::printf("[sampler] voices abandoned: the render never ended them\n");
    }
    preview_stop_wait();
    wait_for([&] { return e.ioIdle(); }, kQuiesceWait, kQuiescePoll);
    return done && e.ioIdle();
}

/* The kit's voices faded while the render still plays this engine, then
 * the engine off the render and every pass out. Leaves the note path closed;
 * the caller opens it. Under the loader lock. */
void release_engine() {
    State& s = st();
    SamplerEngine& e = s.node.engine;
    e.beginMutation();
    if (s.node.active.load(std::memory_order_acquire)) {
        e.allNotesOff();
        wait_for([&] { e.serviceIo(); return !e.anySounding(); }, kFadeWait, kFadePoll);
        s.node.active.store(false, std::memory_order_release);
        std::this_thread::sleep_for(kRenderBarrier);
    }
    const bool idle = io_quiesce();
    e.setKit(nullptr);
    s.store.unload();
    s.source.forget();
    if (idle) {
        s.pool.releaseAll();
    } else {
        std::printf("[sampler] release: pool pages forgotten, not freed (a streaming pass never left)\n");
        s.pool.forgetPages();
    }
    s.retired = 0;
    s.headBytes = 0;
    s.kit = SamplerKit{};
    s.kitId.store(-1, std::memory_order_release);
}

/// A kit's parameters: every voice the engine has. The defaults are what the
/// board's processor and card can carry.
SamplerEngine::Params pc_params() {
    SamplerEngine::Params p;
    p.maxVoices = SamplerEngine::kMaxSounding;
    p.maxStreamingVoices = SamplerEngine::kMaxSounding;
    p.streamBlocks = kStreamBlocks;
    return p;
}

/* Room for an audition with no kit, or beside one that streams nothing. */
void reserve_rings() {
    State& s = st();
    const uint32_t rings = slots_incomplete() > 0
        ? static_cast<uint32_t>(s.params.maxStreamingVoices) * kStreamBlocks : 0;
    s.pool.reserve(rings + kPreviewBlocks);
}

// ── A kit, whole ────────────────────────────────────────────────────────

bool take_kit_now(const TakeSpec& spec) {
    State& s = st();
    release_engine();

    s.params = pc_params();
    s.node.engine.setParams(s.params);

    const uint32_t headBytes = plan_heads(spec.kitPath, spec.pads, spec.layers);
    uint16_t loaded = 0;
    for (uint8_t p = 0; p < SamplerKit::kPads; ++p) {
        loaded += build_pad(spec.kitPath, spec.pads[p], spec.layers, p, headBytes, s.kit.pad[p]);
    }
    if (loaded == 0) {
        std::printf("[sampler] kit %d '%s': no sample could be read\n", spec.kitId, spec.name);
        s.store.unload();
        s.kit = SamplerKit{};
        reserve_rings();
        s.node.engine.endMutation();
        return false;
    }
    reserve_rings();

    s.headBytes = headBytes;
    s.node.engine.setKit(&s.kit);
    s.node.engine.resetCounters();
    s.kitId.store(spec.kitId, std::memory_order_release);
    s.node.active.store(true, std::memory_order_release);
    s.node.engine.endMutation();

    const auto ss = s.store.stats();
    const auto ps = s.pool.stats();
    std::printf("[sampler] kit %d '%s': %u samples (%u stream), head %u kB each, heads %u kB, pool %u kB%s\n",
                spec.kitId, spec.name, (unsigned)ss.slots, (unsigned)slots_incomplete(),
                (unsigned)(headBytes / 1024), (unsigned)(ss.headBytes / 1024),
                (unsigned)(ps.bytesHeld / 1024),
                spec.layersDropped ? " (layers past the store's 64 left out)" : "");
    return true;
}

// ── A kit swapped under a performance ───────────────────────────────────

bool kit_names(uint16_t slot) {
    for (const auto& kp : st().kit.pad) {
        for (uint8_t i = 0; i < kp.layerCount; ++i) {
            if (kp.layers[i].slot == slot) return true;
        }
    }
    return false;
}

/* Give back what no pad names and no voice reads any more. Under the lock. */
void sweep_retired() {
    State& s = st();
    uint64_t left = s.retired;
    for (uint16_t i = 0; left; ++i, left >>= 1) {
        if (!(left & 1)) continue;
        if (s.node.engine.slotInUse(i)) continue;
        s.store.unloadSlot(i);
        s.retired &= ~(1ull << i);
    }
}

/* Pad @p p from its copy; @p plan, the whole incoming kit's, for its first
 * pad -- its heads are sized over all of its files. Under the lock. */
void swap_pad(const TakePadSpec& ps, uint8_t p, const TakeSpec* plan) {
    State& s = st();
    if (plan) {
        s.headBytes = plan_heads(plan->kitPath, plan->pads, plan->layers);
        s.kitId.store(plan->kitId, std::memory_order_release);
    }
    sweep_retired();

    KitPad next;
    build_pad(ps.kitPath, ps.pad, ps.layers, p, s.headBytes, next);
    const KitPad old = s.kit.pad[p];
    /* A note meanwhile plays the pad of either kit: both are loaded, and no
     * old sample goes back while a voice reads it. */
    s.node.engine.replacePad(s.kit, p, next, [] { vTaskDelay(1); });

    for (uint8_t i = 0; i < next.layerCount; ++i) {
        if (next.layers[i].slot < SampleStore::kMaxSlots) s.retired &= ~(1ull << next.layers[i].slot);
    }
    for (uint8_t i = 0; i < old.layerCount; ++i) {
        const uint16_t slot = old.layers[i].slot;
        if (slot < SampleStore::kMaxSlots && !kit_names(slot)) s.retired |= 1ull << slot;
    }
    if (slots_incomplete() > 0) reserve_rings();
    sweep_retired();
}

/* Once nothing old is left waiting, the rings a kit that no longer streams
 * does not need go back. @return true while an old sample still sounds. */
bool settle_retired() {
    State& s = st();
    sweep_retired();
    if (s.retired) return true;
    if (slots_incomplete() == 0) {
        s.pool.trim();
        s.pool.reserve(kPreviewBlocks);
    }
    return false;
}

KitInfo* current_sampler_kit() {
    IKitManager* km = crosspad::getKitManager();
    KitInfo* kit = km ? km->getCurrentKit() : nullptr;
    if (!kit || !kit->parsed || kit->engine == crosspad::KitEngine::Pitched) return nullptr;
    return kit;
}

// ── Callbacks and the streaming thread ──────────────────────────────────

void on_voice_start(uint8_t pad, uint8_t layer, void*) { st().node.reports.push({pad, layer, VoiceReport::Start}); }
void on_voice_end(uint8_t pad, uint8_t layer, void*)   { st().node.reports.push({pad, layer, VoiceReport::End}); }

/* A Loop pad launches on the metronome's bar line: the sequencer's clock in
 * samples, a mixer channel added after this one, so in the render it still
 * stands where the block this engine mixes starts; the engine asks at every
 * note in it. */
bool bar_clock(void*, uint32_t& framesToBar) {
    const crosspad::MetronomeNode& m = getMetronome();
    if (!m.running()) return false;
    const uint32_t within = st().node.within.load(std::memory_order_relaxed);
    framesToBar = m.framesToBar();
    if (framesToBar < within) framesToBar += m.barSamples();
    framesToBar -= within;
    return true;
}

/* A Loop pad muted or waiting for its bar shows its playing colour dimmed;
 * the launch and a voice's end light it again (the reports). */
void loop_led(uint8_t pad, uint8_t key) {
    const auto ls = st().node.engine.loopState(pad, key);
    crosspad::getPadLedController().notifyNoteDimmed(
        pad, ls == SamplerEngine::LoopState::Queued || ls == SamplerEngine::LoopState::Muted);
}

void io_loop(void*) {
    State& s = st();
    for (uint32_t sinceRetire = 0;;) {
        if (s.node.active.load(std::memory_order_acquire) || s.node.engine.previewBusy()) {
            s.node.engine.serviceIo();
        }
        s.node.reports.drain([](const VoiceReport& r) {
            if (r.kind == VoiceReport::Struck) return loop_led(r.pad, r.layer);
            crosspad::getPadLedController().notifyNoteDimmed(r.pad, false);
            if (r.kind == VoiceReport::Start) crosspad_sampler::sampler_on_engine_note_on(r.pad, r.layer);
            else      crosspad_sampler::sampler_on_engine_note_off(r.pad, r.layer);
        });
        const uint32_t period = s.node.engine.voicesActive() || s.node.engine.previewBusy() ? kIoPeriodMs : kIoRestPeriodMs;
        if ((sinceRetire += period) >= kRetirePollMs) {
            sinceRetire = 0;
            std::unique_lock<std::recursive_mutex> lk(s.loader, std::try_to_lock);
            if (lk.owns_lock() && s.retired) settle_retired();
        }
        vTaskDelay(pdMS_TO_TICKS(period));
    }
}

void ensure_started() {
    State& s = st();
    std::lock_guard<std::recursive_mutex> lk(s.loader);
    if (s.started) return;
    s.started = true;

    BlockPool::Config c;
    c.blockBytes = kBlockBytes;
    c.pageBytes  = kPageBytes;
    c.maxPages   = kMaxPages;
    c.alloc = &heap_alloc;
    c.free  = &heap_free;
    c.tableAlloc = &heap_alloc;
    c.tableFree  = &heap_free;
    if (!s.pool.configure(c)) std::printf("[sampler] block pool refused its configuration\n");

    s.store.bind(&s.source, &heap_alloc, &heap_free, nullptr);
    s.params = pc_params();
    s.node.engine.setParams(s.params);
    s.node.engine.bind(&s.pool, &s.store);
    s.node.engine.setNoteCallbacks(&on_voice_start, &on_voice_end, nullptr);
    s.node.engine.setBarClock(&bar_clock, nullptr);
    s.node.engine.setClock(&now_us);
    s.node.engine.setPreviewSource(&s.previewSource);
    s.pool.reserve(kPreviewBlocks);

    xTaskCreate(io_loop, "smp_io", 0, nullptr, 1, nullptr);
}

bool holds_current(uint8_t pad) {
    State& s = st();
    if (!s.node.active.load(std::memory_order_acquire) || pad >= SamplerKit::kPads) return false;
    IKitManager* km = crosspad::getKitManager();
    return km && km->getCurrentKitId() == s.kitId.load(std::memory_order_acquire);
}

} // namespace

// ── Public ──────────────────────────────────────────────────────────────

crosspad::IAudioNode* native_sampler_node() {
    ensure_started();
    return &st().node;
}

bool native_sampler_active() {
    return st().node.active.load(std::memory_order_acquire);
}

bool native_sampler_swap_pad(uint8_t pad, bool fromLoader) {
    if (pad >= SamplerKit::kPads) return false;
    ensure_started();
    State& s = st();
    std::lock_guard<std::recursive_mutex> lk(s.loader);
    KitInfo* kit = current_sampler_kit();
    if (!kit) return false;
    IKitManager* km = crosspad::getKitManager();
    const int wantId = km->getCurrentKitId();

    if (!s.node.active.load(std::memory_order_acquire)) {
        /* The first kit, or the way back from a pitched one: taken whole,
         * every pad -- this one included. A kit none of whose samples could be
         * read is not tried again pad after pad of the same load; a pad edit
         * (a sample given to a kit that had none) tries again. */
        if (fromLoader && s.takeFailed == wantId) return false;
        auto spec = std::make_unique<TakeSpec>();
        if (!crosspad::buildTakeSpec(*kit, wantId, *spec)) return false;
        if (!take_kit_now(*spec)) {
            s.takeFailed = wantId;
            return false;
        }
        s.takeFailed = -1;
        return true;
    }

    auto ps = std::make_unique<TakePadSpec>();
    if (!crosspad::buildTakePadSpec(*kit, wantId, pad, *ps)) return false;
    std::unique_ptr<TakeSpec> plan;
    if (s.kitId.load(std::memory_order_acquire) != wantId) {
        plan = std::make_unique<TakeSpec>();
        if (!crosspad::buildTakeSpec(*kit, wantId, *plan)) return false;
    }
    swap_pad(*ps, pad, plan.get());
    return true;
}

void native_sampler_release() {
    State& s = st();
    std::lock_guard<std::recursive_mutex> lk(s.loader);
    if (!s.started || !s.node.active.load(std::memory_order_acquire)) return;
    release_engine();
    reserve_rings();
    s.node.engine.endMutation();
}

bool native_sampler_pad_ready(uint8_t pad) {
    return holds_current(pad) && st().kit.pad[pad].playable();
}

void native_sampler_note_on(uint8_t pad, uint8_t velocity, int8_t transpose, uint8_t key) {
    if (pad < SamplerKit::kPads) st().node.give(NativeSamplerNode::On, pad, velocity, transpose, key);
}

void native_sampler_note_off(uint8_t pad, uint8_t key) {
    st().node.give(NativeSamplerNode::Off, pad, 0, 0, key);
}

bool native_sampler_arm(uint8_t touch, uint8_t pad, int8_t transpose, uint8_t key) {
    if (!native_sampler_active()) return false;
    return st().node.engine.arm(touch, pad, transpose, key);
}

void native_sampler_play(uint8_t touch, uint8_t pad, uint8_t velocity, int8_t transpose, uint8_t key) {
    if (pad < SamplerKit::kPads) st().node.give(NativeSamplerNode::Fire, pad, velocity, transpose, key, touch);
}

void native_sampler_disarm(uint8_t touch) {
    st().node.engine.disarm(touch);
}

bool native_sampler_pad_sounding(uint8_t pad) {
    return native_sampler_active() && st().node.engine.padSounding(pad);
}

void native_sampler_set_pad_volume(uint8_t pad, int volume) {
    if (!native_sampler_active() || pad >= SamplerKit::kPads) return;
    State& s = st();
    s.kit.pad[pad].gain = SamplerKit::volumeToGain(volume);
    s.node.engine.setPadMixGains(pad, s.kit.pad[pad].gain, s.kit.pad[pad].pan);
}

void native_sampler_set_pad_pan(uint8_t pad, int pan) {
    if (!native_sampler_active() || pad >= SamplerKit::kPads) return;
    State& s = st();
    s.kit.pad[pad].pan = SamplerKit::panToBalance(pan + kPanCentre);
    s.node.engine.setPadMixGains(pad, s.kit.pad[pad].gain, s.kit.pad[pad].pan);
}

bool native_sampler_set_pad_pitch(uint8_t pad, int semitones) {
    if (!native_sampler_active() || pad >= SamplerKit::kPads) return false;
    if (semitones < -kMaxSemitones) semitones = -kMaxSemitones;
    if (semitones >  kMaxSemitones) semitones =  kMaxSemitones;
    st().kit.pad[pad].semitones = static_cast<int8_t>(semitones);
    return true;
}

void native_sampler_stop_pad(uint8_t pad) {
    if (pad < SamplerKit::kPads) st().node.give(NativeSamplerNode::Stop, pad, 0, 0, 0);
}

bool native_sampler_sync_pad_mode(uint8_t pad) {
    if (!holds_current(pad)) return false;
    const KitInfo* kit = crosspad::getKitManager()->getCurrentKit();
    if (!kit || !kit->parsed || pad >= KIT_PADS) return false;
    const uint8_t m = kit->pads[pad].playbackMode;
    st().kit.pad[pad].mode =
        static_cast<PadMode>(m <= static_cast<uint8_t>(PadMode::Loop) ? m : 0);
    return true;
}

int native_sampler_free_slots() {
    const int used = static_cast<int>(st().store.stats().slots);
    const int left = static_cast<int>(SampleStore::kMaxSlots) - used;
    return left > 0 ? left : 0;
}

bool native_sampler_describe(const char* path, uint32_t* frames, uint8_t* channels,
                             uint32_t* rate, uint8_t* bits) {
    const std::string fs = native_sampler_fs_path(path);
    if (fs.empty()) return false;
    State& s = st();
    {
        std::unique_lock<std::recursive_mutex> lk(s.loader, std::try_to_lock);
        if (lk.owns_lock()) {
            for (uint16_t i = 0; i < SampleStore::kMaxSlots; ++i) {
                const SampleStore::Slot* sl = s.store.slot(i);
                if (!sl || fs != sl->path || sl->desc.frames == 0) continue;
                if (frames)   *frames = sl->desc.frames;
                if (channels) *channels = sl->desc.channels;
                if (rate)     *rate = sl->desc.sampleRate;
                if (bits)     *bits = 16;
                return true;
            }
        }
    }
    PcSampleSource::Entry e;
    if (!PcSampleSource::parse(fs.c_str(), e)) return false;
    if (frames)   *frames = e.frames;
    if (channels) *channels = e.channels;
    if (rate)     *rate = e.rate;
    if (bits)     *bits = 16;
    return true;
}

bool native_sampler_waveform(const char* path, int16_t* out, uint32_t count, uint32_t start,
                             uint32_t end) {
    if (!out || count == 0) return false;
    const std::string fs = native_sampler_fs_path(path);
    PcSampleSource::Entry e;
    if (fs.empty() || !PcSampleSource::parse(fs.c_str(), e)) return false;
    if (end == 0 || end > e.frames) end = e.frames;
    if (start >= end) start = 0;
    const uint32_t range = end - start;
    if (range == 0) return false;

    /* Peak per bin: an averaged bin makes a transient look like a ramp. */
    std::vector<int16_t> tmp(static_cast<size_t>(kWaveChunkFrames) * e.channels);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t b0 = start + static_cast<uint32_t>((static_cast<uint64_t>(i) * range) / count);
        uint32_t b1 = start + static_cast<uint32_t>((static_cast<uint64_t>(i + 1) * range) / count);
        if (b1 > end) b1 = end;
        int16_t pk = 0;
        for (uint32_t f = b0; f < b1;) {
            const uint32_t want = (b1 - f) < kWaveChunkFrames ? (b1 - f) : kWaveChunkFrames;
            const uint32_t got = PcSampleSource::readEntry(fs.c_str(), e, f, want, tmp.data());
            if (got == 0) break;
            for (uint32_t k = 0; k < got; ++k) {
                const int16_t v = tmp[static_cast<size_t>(k) * e.channels];
                if (std::abs(static_cast<int>(v)) > std::abs(static_cast<int>(pk))) pk = v;
            }
            f += got;
        }
        out[i] = pk;
    }
    return true;
}

WaveColumnsState native_sampler_waveform_columns(const char* path, uint32_t start, uint32_t end,
                                                 uint32_t cols, int16_t* lo, int16_t* hi) {
    return wave_columns_of_file(native_sampler_fs_path(path), start, end, cols, lo, hi);
}

bool native_sampler_preview(const char* path, uint32_t start, uint32_t end, int volume, int pan) {
    ensure_started();
    SamplerEngine& e = st().node.engine;
    if (!path || !path[0]) { e.previewStop(); return true; }
    if (end == UINT32_MAX) end = 0;
    const std::string fs = native_sampler_fs_path(path);
    return e.previewStart(fs.c_str(), start, end,
                          SamplerKit::volumeToGain(volume > 0 ? volume : kUnityVolume),
                          SamplerKit::panToBalance(pan + kPanCentre));
}

void native_sampler_scope_enable(bool on) {
    crosspad::ScopeTap& scope = st().node.scope;
    if (!on) { scope.setEnabled(false); return; }
    if (scope.enabled()) return;
    scope.clear();
    scope.setEnabled(true);
}

uint32_t native_sampler_scope_snapshot(float* out, uint32_t maxSamples, uint32_t* sampleRate) {
    crosspad::ScopeTap& scope = st().node.scope;
    if (sampleRate) *sampleRate = scope.sampleRate();
    return scope.snapshot(out, maxSamples);
}

uint32_t native_sampler_voices() { return st().node.engine.voicesActive(); }

NativeSamplerStats native_sampler_stats() {
    State& s = st();
    NativeSamplerStats r;
    r.peak = s.node.peak.exchange(0.0f, std::memory_order_relaxed);
    r.renderLoad = s.node.renderLoad.exchange(0.0f, std::memory_order_relaxed);
    r.freeSlots = native_sampler_free_slots();
    r.activeVoices = s.node.engine.voicesActive();
    const auto c = s.node.engine.counters();
    r.underruns = c.underruns;
    r.droppedNotes = c.notesDropped;
    return r;
}

NativeSamplerLoops native_sampler_loops() {
    State& s = st();
    NativeSamplerLoops r;
    for (uint8_t p = 0; p < SamplerKit::kPads; ++p) {
        char c = '.';
        if (s.node.active.load(std::memory_order_acquire)) {
            switch (s.node.engine.loopState(p)) {
            case SamplerEngine::LoopState::Queued:  c = 'q'; break;
            case SamplerEngine::LoopState::Playing: c = 'P'; break;
            case SamplerEngine::LoopState::Muted:   c = 'm'; break;
            case SamplerEngine::LoopState::Idle:    break;
            }
        }
        r.states[p] = c;
    }
    const auto c = s.node.engine.counters();
    r.queued = c.loopsQueued;
    r.launched = c.loopsLaunched;
    r.clockRunning = bar_clock(nullptr, r.framesToBar);
    return r;
}

} // namespace crosspad_pc
