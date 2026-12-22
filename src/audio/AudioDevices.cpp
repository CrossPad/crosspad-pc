/**
 * @file AudioDevices.cpp
 * @brief See AudioDevices.hpp.
 */

#include "AudioDevices.hpp"

#include "DevicePrefs.hpp"
#include "InstanceEnv.hpp"
#include "audio/OutputRoute.hpp"
#include "audio/PcAudioModule.hpp"
#include "audio/RtGate.hpp"
#include "audio/audio_platform.hpp"
#include "pc_stubs/pc_platform.h"
#ifdef USE_VIRTUAL_AUDIO
#include "audio/virtual/IVirtualSinkManager.hpp"
#endif
#ifdef USE_PIPEWIRE
#include "audio/pipewire/PwContext.hpp"
#include "audio/pipewire/PwDefaultSinkGuard.hpp"
#include "audio/pipewire/PwVirtualSinkCapture.hpp"
#include "audio/pipewire/PwVirtualSource.hpp"
#endif

#include <RtAudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace audio_devices {

static PcAudioOutput pcAudio;      // OUT1
static PcAudioOutput pcAudio2;     // OUT2
static PcAudioInput  pcAudioIn1;   // IN1
static PcAudioInput  pcAudioIn2;   // IN2

/// The rate the audio module renders at, once it is set up: an output opened
/// on a sink later has to run at it. 0 before.
static std::atomic<uint32_t> s_outRate{0};

#ifdef USE_VIRTUAL_AUDIO
static std::unique_ptr<crosspad_pc::IVirtualSinkManager> s_virtualSinkManager;
// The virtual-sink monitor capturers now live in audio_platform (Linux-only
// PulseMonitorCapture), reached through startVirtualCapture / virtualCaptureOpen
// so this file carries no Linux capture type.
#ifdef USE_PIPEWIRE
// Native PipeWire session orchestration: default-sink takeover guard and the
// OUT1-tap virtual source ("CrossPad Out"). Only meaningful when the native
// PW backend is active (s_virtualSinkManager->input(i) != nullptr).
static crosspad_pc::PwDefaultSinkGuard s_pwGuard;
static crosspad_pc::PwVirtualSource s_pwSource;
#endif
#endif

/// Told what a slot plays or hears when that changes on its own or by a pick.
static SlotChanged s_onSlotChanged = nullptr;
void setOnSlotChanged(SlotChanged cb) { s_onSlotChanged = cb; }
static void slotChanged(bool isOut, int slot, bool connected, std::string label) {
    if (s_onSlotChanged) s_onSlotChanged(isOut, slot, connected, std::move(label));
}

/// Names of the output devices with 2+ output channels. A device is named,
/// never numbered: RtAudio numbers devices per instance, so an id from this
/// enumeration can mean another device, or none, to the instance that opens
/// it (PcAudioOutput::begin resolves the name itself).
static std::vector<std::string> enumerateAudioOutputDevices() {
    std::vector<std::string> result;
    RtAudio probe;
    for (unsigned int id : probe.getDeviceIds()) {
        RtAudio::DeviceInfo info = probe.getDeviceInfo(id);
        if (info.outputChannels >= 2) result.push_back(info.name);
    }
    return result;
}

/// Names of the input devices with 2+ input channels.
static std::vector<std::string> enumerateAudioInputDevices() {
    std::vector<std::string> result;
    RtAudio probe;
    for (unsigned int id : probe.getDeviceIds()) {
        RtAudio::DeviceInfo info = probe.getDeviceInfo(id);
        if (info.inputChannels >= 2) result.push_back(info.name);
    }
    return result;
}

/// Put a device CrossPad has open back on a list it is missing from: ALSA
/// does not probe a hardware device that is in use.
static void addOpenDevice(std::vector<std::string>& devices, const std::string& name) {
    if (!name.empty() && std::find(devices.begin(), devices.end(), name) == devices.end())
        devices.push_back(name);
}

/// Devices that play into the SYSTEM DEFAULT sink, wherever it is.
static bool isLoopbackRiskDevice(const std::string& name) {
    return name.find("Default ALSA Device") != std::string::npos ||
           name.find("PulseAudio Sound Server") != std::string::npos;
}

/// The boot opens the outputs before the takeover runs; while it is still to
/// come, the default counts as CrossPad's already.
static std::atomic<bool> s_takeoverPending{false};

/// The system default sink is one of CrossPad's own (this run's takeover, or
/// another simulator's), so an output following it would play into a
/// CrossPad input: silence for the user and a feedback path.
static bool defaultIsCrossPads() {
#ifdef USE_PIPEWIRE
    if (s_pwGuard.active() || s_takeoverPending.load()) return true;
#endif
    return crosspad_pc::out_route::isCrossPadSink(
        crosspad_pc::audio_platform::currentDefaultSink());
}

/* ── Output routes ────────────────────────────────────────────────────────
 * What an output is open on. `wanted` is the user's pick (what the
 * preferences hold); `open` is what plays, which differs while the pick is
 * unusable: a device that will not open, a sink that went away, or the
 * system default while that is a CrossPad sink. An output is never left on a
 * CrossPad sink: a route that would follow such a default is replaced by a
 * named real sink (out_route::safeSinks), and the route watch puts it back
 * on its pick once that works again. */
struct OutRoute {
    enum class Kind { None, Default, Device, Sink };
    Kind        kind = Kind::None;
    std::string id;     ///< Device: RtAudio device name. Sink: sink name.
    std::string label;  ///< what the jack panel shows
    /// Sink: it was the default sink when the stream was created. The sound
    /// server then makes the stream follow the default instead of the sink
    /// (PipeWire's pulse layer does), so it moves with the default after all.
    bool        viaDefault = false;
    bool same(const OutRoute& o) const { return kind == o.kind && id == o.id; }
    bool followsDefault() const {
        return kind == Kind::Default || (kind == Kind::Device && isLoopbackRiskDevice(id))
            || (kind == Kind::Sink && viaDefault);
    }
};
static OutRoute s_outWanted[2];
static OutRoute s_outOpen[2];
/// A picked sink that is listed but would not open (one that never plays, an
/// HDMI port with nothing on it): the route watch does not go back to it
/// until it has gone and come back, or every attempt would drop the output.
static std::string s_outRefusedSink[2];
/// The device name of an input that died, to open again when it is back.
static std::string s_inLost[2];
/// The virtual sink an input slot hears since the boot, by the name its list
/// shows; empty when it hears something else. s_audioSelMutex.
static std::string s_inSink[2];

/// The real sink @p sink is listed by the sound server right now.
static bool sinkListed(const std::string& sink) {
    for (auto& s : crosspad_pc::audio_platform::outputSinkCandidates())
        if (s.name == sink) return true;
    return false;
}

PcAudioOutput& outputOf(int slot) { return slot == 0 ? pcAudio : pcAudio2; }
PcAudioInput&  inputOf(int slot) { return slot == 0 ? pcAudioIn1 : pcAudioIn2; }

/// Open exactly @p r on the slot. Refuses a sink that is not among the real
/// ones the server lists (gone, unplugged, a CrossPad sink), and a route that
/// follows the default while the default is a CrossPad sink.
static bool openRouteExactly(int slot, OutRoute r) {
    auto& out = outputOf(slot);
    out.end();
    s_outOpen[slot] = {};
    bool ok = false;
    switch (r.kind) {
    case OutRoute::Kind::None:
        return false;
    case OutRoute::Kind::Default:
    case OutRoute::Kind::Device:
        if (r.followsDefault() && defaultIsCrossPads()) return false;
        ok = out.begin(r.kind == OutRoute::Kind::Device ? r.id : std::string{},
                       s_outRate.load(), out.getBufferSize());
        if (ok) r.label = out.getCurrentDeviceName();
        break;
    case OutRoute::Kind::Sink: {
        if (crosspad_pc::out_route::isCrossPadSink(r.id)) return false;
        bool listed = false;
        for (auto& c : crosspad_pc::audio_platform::outputSinkCandidates()) {
            if (c.name != r.id) continue;
            listed = true;
            if (r.label.empty()) r.label = c.description;
        }
        if (!listed) return false;
        r.viaDefault = r.id == crosspad_pc::audio_platform::currentDefaultSink();
        ok = out.beginOnSink(r.id, s_outRate.load(), out.getBufferSize());
        break;
    }
    }
    if (ok) s_outOpen[slot] = r;
    return ok;
}

/// Open the slot's pick, or, when it cannot be used, the first real sink of
/// out_route::safeSinks that opens, then the system default if that is safe.
/// Says which in the log. False only when nothing opens.
static bool openOutput(int slot, const OutRoute& want) {
    if (want.kind == OutRoute::Kind::None) {
        outputOf(slot).end();
        s_outOpen[slot] = {};
        return false;
    }
    if (openRouteExactly(slot, want)) {
        s_outRefusedSink[slot].clear();
        return true;
    }
    if (want.kind == OutRoute::Kind::Sink && sinkListed(want.id)) s_outRefusedSink[slot] = want.id;
    const std::string what = want.kind == OutRoute::Kind::Default ? "the system default"
                           : "'" + want.id + "'";
    if (want.followsDefault() && defaultIsCrossPads())
        printf("[Audio] OUT%d: %s is CrossPad's own input, not following it\n", slot + 1,
               what.c_str());
    else
        printf("[Audio] OUT%d: %s would not open\n", slot + 1, what.c_str());

    std::string userDefault;
#ifdef USE_PIPEWIRE
    if (s_pwGuard.active()) userDefault = s_pwGuard.previousSink();
#endif
    if (userDefault.empty()) userDefault = crosspad_pc::audio_platform::currentDefaultSink();
    std::string beforeCrash;
    setDevicePrefs([&](DevicePreferences& p) { beforeCrash = p.pwPrevDefaultSink; });
    std::vector<std::string> real;
    for (auto& s : crosspad_pc::audio_platform::outputSinkCandidates()) real.push_back(s.name);
    for (const auto& c : crosspad_pc::out_route::safeSinks(userDefault, beforeCrash, real)) {
        if (want.kind == OutRoute::Kind::Sink && c.sink == want.id) continue;
        if (openRouteExactly(slot, {OutRoute::Kind::Sink, c.sink, {}})) {
            printf("[Audio] OUT%d -> sink '%s' (%s)\n", slot + 1, c.sink.c_str(),
                   crosspad_pc::out_route::describe(c.why));
            return true;
        }
    }
    if (want.kind != OutRoute::Kind::Default &&
        openRouteExactly(slot, {OutRoute::Kind::Default, {}, {}})) {
        printf("[Audio] OUT%d -> the system default (%s)\n", slot + 1,
               s_outOpen[slot].label.c_str());
        return true;
    }
    printf("[Audio] OUT%d: no output would open\n", slot + 1);
    return false;
}

/// One selectable entry of the OUT1/OUT2 dropdowns: an RtAudio device
/// (paSinkName empty), or a sound-server sink RtAudio does not list.
struct OutUiEntry {
    std::string label;
    std::string paSinkName;
};

/// Single source of truth for what the OUT dropdowns offer (minus "(None)").
/// Applies the feedback-loop guard and the PA-sink overlap dedupe so the
/// populate site and the selection callback can never disagree on labels.
static std::vector<OutUiEntry> buildOutDeviceUiEntries() {
    std::vector<OutUiEntry> entries;
    auto outDevices = enumerateAudioOutputDevices();
    for (const auto& open : s_outOpen)
        if (open.kind == OutRoute::Kind::Device) addOpenDevice(outDevices, open.id);
    const bool guard = defaultIsCrossPads();
    for (auto& d : outDevices) {
        if (guard && isLoopbackRiskDevice(d)) continue;
        entries.push_back({d, {}});
    }
    // Add sound-server sinks RtAudio's backend missed — typically the
    // motherboard analog jack and the active HDMI display. The platform layer
    // supplies the candidate list (empty off-Linux / when virtual audio is
    // off); the overlap dedupe below is portable string work. Token-overlap on
    // long, hardware-identifying tokens only; generic words would falsely flag
    // e.g. the Pro Audio sink as a duplicate.
    static const std::vector<std::string> kStopWords = {
        "Audio", "HD-Audio", "Generic", "Output", "Stereo", "Default",
        "Pro", "Sound", "Server", "Pulse", "PulseAudio", "ALSA",
        "Device", "Analog", "Digital", "Family"
    };
    auto isStopWord = [](const std::string& w) {
        for (auto& sw : kStopWords) if (w == sw) return true;
        return false;
    };
    auto overlapsRtAudio = [&](const std::string& paDesc) {
        std::istringstream tok(paDesc);
        std::string w;
        while (tok >> w) {
            if (w.size() < 6 || isStopWord(w)) continue;
            for (auto& d : outDevices) {
                if (d.find(w) != std::string::npos) return true;
            }
        }
        return false;
    };
    for (auto& s : crosspad_pc::audio_platform::outputSinkCandidates()) {
        if (!overlapsRtAudio(s.description))
            entries.push_back({s.description, s.name});
    }
    // Stable, enumeration-order-independent ordering, so the list a client
    // shows and the list it picks from agree on positions.
    std::sort(entries.begin(), entries.end(),
              [](const OutUiEntry& a, const OutUiEntry& b) { return a.label < b.label; });
    return entries;
}

/* ── Cached UI device lists + thread-safe selection ─────────────────────
 * The dropdowns are populated from these caches, and a pick is resolved by
 * its label, never by its position: a refresh between showing a list and
 * clicking it (the control port lists too) may have moved every entry. The
 * caches refresh on every populate and on every remote *_list. */
struct InUiEntry {
    std::string  label;              ///< what the dropdown shows
    std::string  deviceName;         ///< RtAudio device name; empty for a virtual sink
    std::string  captureDeviceName;  ///< virtual-sink capture target (Pulse)
    bool         isVirtual = false;
};

static std::vector<OutUiEntry> s_outUiCache;
static std::vector<InUiEntry>  s_inUiCache;

// Serialises device switching: the UI runs it on a worker thread so the LVGL
// thread never blocks on an ALSA/PulseAudio open, the remote-control server
// runs it on its TCP thread and the route watch on its own — all go through
// this lock.
static std::mutex s_audioSelMutex;

/// IN dropdown entries: physical RtAudio inputs relabelled with PipeWire
/// source descriptions (parity with the OUT dropdown), the hw:/plughw:/
/// sysdefault: aliases of one card collapsed to a single entry, then
/// CrossPad's virtual sinks appended at the end.
static std::vector<InUiEntry> buildInDeviceUiEntries() {
    std::vector<InUiEntry> entries;
    auto inDevices = enumerateAudioInputDevices();
    for (const auto* in : {&pcAudioIn1, &pcAudioIn2})
        if (in->isOpen()) addOpenDevice(inDevices, in->getCurrentDeviceName());
    // Relabel with PipeWire source descriptions where available; portable
    // builds get the raw RtAudio names back. Labels line up with inDevices.
    auto labels = crosspad_pc::audio_platform::prettyInputLabels(inDevices);
    std::set<std::string> seen;
    for (size_t i = 0; i < inDevices.size(); ++i) {
        const std::string& label = labels[i];
        if (!seen.insert(label).second) continue;   // dedupe aliases of one card
        entries.push_back({label, inDevices[i], {}, false});
    }
#if defined(USE_VIRTUAL_AUDIO)
    // CrossPad's own virtual sinks (system-wide mixer inputs). The manager is
    // a no-op off-Linux, so list() is empty there and nothing is appended.
    if (s_virtualSinkManager) {
        for (auto& v : s_virtualSinkManager->list())
            entries.push_back({v.displayName, {}, v.captureDeviceName, true});
    }
#endif
    // Same enumeration-order-independence as the OUT list.
    std::sort(entries.begin(), entries.end(),
              [](const InUiEntry& a, const InUiEntry& b) { return a.label < b.label; });
    return entries;
}

/// Rebuild the OUT cache and return the dropdown labels ("(None)" at index 0).
/// Locked because the remote-control thread lists while the LVGL thread may
/// be populating, and the selection functions read the cache under the lock.
std::vector<std::string> refreshOutUiCache() {
    std::lock_guard<std::mutex> lk(s_audioSelMutex);
    s_outUiCache = buildOutDeviceUiEntries();
    std::vector<std::string> names;
    names.push_back("(None)");
    for (auto& e : s_outUiCache) names.push_back(e.label);
    return names;
}

/// Rebuild the IN cache and return the dropdown labels ("(None)" at index 0).
std::vector<std::string> refreshInUiCache() {
    std::lock_guard<std::mutex> lk(s_audioSelMutex);
    s_inUiCache = buildInDeviceUiEntries();
    std::vector<std::string> names;
    names.push_back("(None)");
    for (auto& e : s_inUiCache) names.push_back(e.label);
    return names;
}

/// The cached entry shown as @p label, the cache rebuilt once when it has
/// none (it may predate the entry). Call with s_audioSelMutex held.
template <typename Entry>
static const Entry* findUiEntry(std::vector<Entry>& cache, std::vector<Entry> (*build)(),
                                const std::string& label) {
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& e : cache)
            if (e.label == label) return &e;
        if (pass == 0) cache = build();
    }
    return nullptr;
}

/// Apply an OUT pick, named by its dropdown label ("" = "(None)"). A pick
/// that will not open is refused and the slot goes back to what it played
/// (or a safe fallback), so a bad pick never leaves the output silent; only
/// a pick that opened is saved. Blocking (RtAudio/PA open) — never call from
/// the LVGL thread; wrap it in a worker.
/// @return true if a device is connected on the slot afterwards; @p outLabel
///         is what it plays.
bool appAudioOutSelect(int slot, const std::string& label, std::string& outLabel) {
    std::lock_guard<std::mutex> lk(s_audioSelMutex);
    OutRoute want;
    if (!label.empty()) {
        const OutUiEntry* sel = findUiEntry(s_outUiCache, &buildOutDeviceUiEntries, label);
        if (!sel) {
            printf("[Audio] OUT%d: '%s' is not on the list any more\n", slot + 1, label.c_str());
            outLabel = s_outOpen[slot].label;
            return outputOf(slot).isOpen();
        }
        want = sel->paSinkName.empty()
                   ? OutRoute{OutRoute::Kind::Device, sel->label, sel->label}
                   : OutRoute{OutRoute::Kind::Sink, sel->paSinkName, sel->label};
    }
    bool connected = openRouteExactly(slot, want);
    if (connected || want.kind == OutRoute::Kind::None) {
        s_outWanted[slot] = want;
        setDevicePrefs([&](DevicePreferences& p) {
            std::string& name = slot == 0 ? p.audioOut1 : p.audioOut2;
            std::string& pa   = slot == 0 ? p.audioOut1Pa : p.audioOut2Pa;
            name = want.kind == OutRoute::Kind::None ? std::string{} : want.label;
            pa   = want.kind == OutRoute::Kind::Sink ? want.id : std::string{};
        });
        saveDevicePrefs();
    } else {
        printf("[Audio] OUT%d: '%s' refused, back to the previous output\n", slot + 1,
               label.c_str());
        connected = openOutput(slot, s_outWanted[slot]);
    }
    outLabel = connected ? s_outOpen[slot].label : std::string{};
    return connected;
}

/// The same, by position in the current OUT list (the control port's form).
bool appAudioOutSelectIdx(int slot, int uiIndex, std::string& outLabel) {
    std::string label;
    {
        std::lock_guard<std::mutex> lk(s_audioSelMutex);
        if (uiIndex > 0 && static_cast<size_t>(uiIndex) <= s_outUiCache.size())
            label = s_outUiCache[uiIndex - 1].label;
        else if (uiIndex > 0) {
            outLabel = s_outOpen[slot].label;
            return outputOf(slot).isOpen();
        }
    }
    return appAudioOutSelect(slot, label, outLabel);
}

/// Apply an IN pick, named by its dropdown label ("" = "(None)"). Blocking —
/// same worker-thread rule as appAudioOutSelect.
bool appAudioInSelect(int slot, const std::string& label, std::string& outLabel) {
    std::lock_guard<std::mutex> lk(s_audioSelMutex);
    auto& input = (slot == 0) ? pcAudioIn1 : pcAudioIn2;
    s_inLost[slot].clear();   // a pick replaces the device that went away
    s_inSink[slot].clear();
    // Tear down whichever capturer was bound to this slot — saves juggling
    // state when switching between physical mics and virtual sinks. Both the
    // RtAudio input and the (platform-owned) virtual capturer get stopped.
    input.end();
    crosspad_pc::audio_platform::stopVirtualCapture(slot);
    if (label.empty()) {
        outLabel.clear();
        pc_platform_set_audio_input(slot, nullptr);
        setDevicePrefs([&](DevicePreferences& p) {
            if (slot == 0) p.audioIn1.clear(); else p.audioIn2.clear();
        });
        saveDevicePrefs();
        return false;
    }
    const InUiEntry* found = findUiEntry(s_inUiCache, &buildInDeviceUiEntries, label);
    if (!found) { saveDevicePrefs(); return false; }
    const InUiEntry sel = *found;
    bool connected = false;
    if (!sel.isVirtual && !sel.deviceName.empty()) {
        input.begin(sel.deviceName, s_outRate.load());
        connected = input.isOpen();
        if (connected) pc_platform_set_audio_input(slot, &input);
        outLabel = sel.label;   // store the shown label, not the raw device name
        setDevicePrefs([&](DevicePreferences& p) {
            if (slot == 0) p.audioIn1 = sel.label; else p.audioIn2 = sel.label;
        });
    }
    else if (sel.isVirtual) {
        const uint32_t rate = s_outRate.load();
        if (auto* cap = crosspad_pc::audio_platform::startVirtualCapture(
                slot, sel.captureDeviceName, rate)) {
            connected = true;
            outLabel = sel.label;
            pc_platform_set_audio_input(slot, cap);
            setDevicePrefs([&](DevicePreferences& p) {
                if (slot == 0) p.audioIn1 = sel.label; else p.audioIn2 = sel.label;
            });
        }
    }
    saveDevicePrefs();
    return connected;
}

/// The same, by position in the current IN list (the control port's form).
bool appAudioInSelectIdx(int slot, int uiIndex, std::string& outLabel) {
    std::string label;
    {
        std::lock_guard<std::mutex> lk(s_audioSelMutex);
        if (uiIndex > 0 && static_cast<size_t>(uiIndex) <= s_inUiCache.size())
            label = s_inUiCache[uiIndex - 1].label;
        else if (uiIndex > 0)
            return false;
    }
    return appAudioInSelect(slot, label, outLabel);
}

#ifdef USE_VIRTUAL_AUDIO
/// The route watch: every couple of seconds put an output back on its pick
/// once that works again, and take it off a route that broke -- its sink went
/// away (the server then moves the stream to the default), or the default it
/// follows became a CrossPad sink. The jack panel is told what plays.
static std::atomic<bool> s_routeWatchRun{false};
static std::atomic<bool> s_routeWatchBusy{false};

/// A device that stopped serving its stream is closed at once (a dead ALSA
/// stream spins) and opened again after a wait that doubles while it keeps dying.
static StreamRetry s_outRetry[2], s_inRetry[2];

static void routeWatchTick() {
    static uint32_t s_tick = 0;
    ++s_tick;
    for (int slot = 0; slot < 2; ++slot) {
        std::string label;
        bool connected = false;
        {
            std::unique_lock<std::mutex> lk(s_audioSelMutex, std::try_to_lock);
            if (!lk.owns_lock()) return;   // a pick is being applied
            const OutRoute want = s_outWanted[slot];
            const OutRoute open = s_outOpen[slot];
            if (want.kind == OutRoute::Kind::None) continue;
            if (open.kind != OutRoute::Kind::None && outputOf(slot).failed()) {
                printf("[Audio] OUT%d: '%s' stopped taking audio; closing it\n", slot + 1,
                       open.label.c_str());
                outputOf(slot).end();
                s_outOpen[slot] = {};
                s_outRetry[slot].died();
            } else {
                bool broken, canReturn = false;
                if (open.kind == OutRoute::Kind::None) {
                    broken = s_outRetry[slot].due();
                } else {
                    broken = (open.followsDefault() && defaultIsCrossPads())
                        || (open.kind == OutRoute::Kind::Sink && !sinkListed(open.id));
                }
                // Back to the pick: its sink is there again (and was not refused
                // while there), or the default it follows is no longer CrossPad's
                // (only then was it replaced by a sink), or its device is back.
                if (open.kind != OutRoute::Kind::None && !open.same(want)) {
                    if (want.kind == OutRoute::Kind::Sink) {
                        if (!sinkListed(want.id)) s_outRefusedSink[slot].clear();
                        else canReturn = s_outRefusedSink[slot] != want.id;
                    } else if (want.kind == OutRoute::Kind::Device && !want.followsDefault()) {
                        if (s_tick % 5 == 0 && s_outRetry[slot].due()) {
                            const auto names = enumerateAudioOutputDevices();
                            canReturn = std::find(names.begin(), names.end(), want.id) != names.end();
                            if (canReturn) s_outRetry[slot].wait();
                        }
                    } else {
                        canReturn = want.followsDefault() && open.kind == OutRoute::Kind::Sink
                                 && !defaultIsCrossPads();
                    }
                }
                if (!broken && !canReturn) continue;
                printf("[Audio] OUT%d: %s\n", slot + 1,
                       broken ? "its sink went away, the default it follows is CrossPad's, or it has none; re-routing"
                              : "its pick works again, going back to it");
                connected = openOutput(slot, want);
                if (!connected) s_outRetry[slot].died();
                label = connected ? s_outOpen[slot].label : std::string{};
            }
        }
        slotChanged(true, slot, connected, std::move(label));
    }
    for (int slot = 0; slot < 2; ++slot) {
        std::unique_lock<std::mutex> lk(s_audioSelMutex, std::try_to_lock);
        if (!lk.owns_lock()) return;
        PcAudioInput& in = slot == 0 ? pcAudioIn1 : pcAudioIn2;
        bool connected = false;
        if (in.isOpen() && in.failed()) {
            s_inLost[slot] = in.getCurrentDeviceName();
            printf("[Audio] IN%d: '%s' stopped giving audio; closing it\n", slot + 1,
                   s_inLost[slot].c_str());
            in.end();
            s_inRetry[slot].died();
        } else if (!s_inLost[slot].empty() && s_inRetry[slot].due()) {
            if (!in.begin(s_inLost[slot], s_outRate.load())) { s_inRetry[slot].died(); continue; }
            pc_platform_set_audio_input(slot, &in);
            s_inLost[slot].clear();
            connected = true;
        } else {
            continue;
        }
        slotChanged(false, slot, connected, connected ? in.getCurrentDeviceName() : std::string{});
    }
}

/// Detached, so a process that ends without the shutdown is not stopped by a
/// joinable thread; routeWatchStop() waits for a tick in progress instead.
void routeWatchStart() {
    if (s_routeWatchRun.exchange(true)) return;
    std::thread([] {
        while (s_routeWatchRun.load()) {
            for (int i = 0; i < 20 && s_routeWatchRun.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            s_routeWatchBusy.store(true);
            if (s_routeWatchRun.load()) routeWatchTick();
            s_routeWatchBusy.store(false);
        }
    }).detach();
}

void routeWatchStop() {
    s_routeWatchRun.store(false);
    while (s_routeWatchBusy.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
}
#endif

void open(uint32_t engineRate) {
    s_outRate = engineRate;
    if (crosspad_pc::instance::audioEnabled()) {
        DevicePreferences prefs;
        setDevicePrefs([&](DevicePreferences& p) { prefs = p; });
#ifdef USE_PIPEWIRE
        // The takeover below runs when this holds (and the native backend
        // makes the virtual sinks, which PwContext::init() answers).
        s_takeoverPending = crosspad_pc::instance::defaultSinkTakeoverAllowed() &&
                            prefs.pwTakeoverDefault && crosspad_pc::PwContext::instance().init();
#endif
        auto pick = [](const std::string& name, const std::string& pa) {
            if (!pa.empty())   return OutRoute{OutRoute::Kind::Sink, pa, name};
            if (!name.empty()) return OutRoute{OutRoute::Kind::Device, name, name};
            return OutRoute{OutRoute::Kind::Default, {}, {}};
        };
        std::lock_guard<std::mutex> lk(s_audioSelMutex);
        s_outWanted[0] = pick(prefs.audioOut1, prefs.audioOut1Pa);
        s_outWanted[1] = pick(prefs.audioOut2, prefs.audioOut2Pa);
        openOutput(0, s_outWanted[0]);
        openOutput(1, s_outWanted[1]);
    }
    pc_platform_set_audio_output_2(&pcAudio2);

    // ── Audio IN1/IN2: auto-connect saved devices ──
    pc_platform_set_audio_input(0, &pcAudioIn1);
    pc_platform_set_audio_input(1, &pcAudioIn2);

#ifdef USE_VIRTUAL_AUDIO
    // Create OS-visible virtual sinks ("CrossPad IN 1/2" and "IN 3/4") that other
    // apps and DAWs can route audio to. RtAudio's monitor-source discovery
    // runs afterwards — the sinks must exist before enumerateAudioInputDevices.
    if (crosspad_pc::instance::audioEnabled()) {
        s_virtualSinkManager = crosspad_pc::makeVirtualSinkManager();
        if (s_virtualSinkManager) {
            if (!s_virtualSinkManager->setup(2, engineRate)) {
                printf("[VirtSink] Virtual sinks not available: %s\n",
                       s_virtualSinkManager->errorHint().c_str());
            }
        }
    }
#endif

    {
#if defined(USE_VIRTUAL_AUDIO)
        // Prefer virtual sinks over saved physical inputs — the whole point of
        // the feature is that CrossPad becomes a system-wide mixer by default.
        // Off-Linux the manager is a no-op (empty list, null input) and the
        // monitor capturer returns nullptr, so both slots fall through to
        // RtAudio without a platform #ifdef here.
        bool in1Virtual = false, in2Virtual = false;
        if (s_virtualSinkManager) {
            auto sinks = s_virtualSinkManager->list();
            // Native PW backend exposes each sink directly as an IAudioInput —
            // no libpulse monitor round-trip. input() returns nullptr for the
            // pactl/RtAudio fallback backend, in which case we use the platform
            // monitor capturer below. (input() is on the base interface.)
            crosspad::IAudioInput* nativeIn1 = s_virtualSinkManager->input(0);
            crosspad::IAudioInput* nativeIn2 = s_virtualSinkManager->input(1);
            if (nativeIn1) {
                printf("[Audio] IN1 connected to native virtual sink (%s)\n", crosspad_pc::instance::nodeName("crosspad_vin1").c_str());
                pc_platform_set_audio_input(0, nativeIn1);
                in1Virtual = true;
            } else if (sinks.size() >= 1) {
                if (auto* cap = crosspad_pc::audio_platform::startVirtualCapture(
                        0, sinks[0].captureDeviceName, engineRate)) {
                    printf("[Audio] IN1 connected to virtual sink: %s\n",
                           sinks[0].displayName.c_str());
                    pc_platform_set_audio_input(0, cap);
                    in1Virtual = true;
                }
            }
            if (nativeIn2) {
                printf("[Audio] IN2 connected to native virtual sink (%s)\n", crosspad_pc::instance::nodeName("crosspad_vin2").c_str());
                pc_platform_set_audio_input(1, nativeIn2);
                in2Virtual = true;
            } else if (sinks.size() >= 2) {
                if (auto* cap = crosspad_pc::audio_platform::startVirtualCapture(
                        1, sinks[1].captureDeviceName, engineRate)) {
                    printf("[Audio] IN2 connected to virtual sink: %s\n",
                           sinks[1].displayName.c_str());
                    pc_platform_set_audio_input(1, cap);
                    in2Virtual = true;
                }
            }
        }
        if (s_virtualSinkManager) {
            const auto sinks = s_virtualSinkManager->list();
            std::lock_guard<std::mutex> lk(s_audioSelMutex);
            if (in1Virtual && sinks.size() >= 1) s_inSink[0] = sinks[0].displayName;
            if (in2Virtual && sinks.size() >= 2) s_inSink[1] = sinks[1].displayName;
        }
        // Block RtAudio fallback for slots that are already serviced by the
        // Pulse capturer — no need to race two capture paths for the same
        // logical input.
        const bool in1Skip = in1Virtual;
        const bool in2Skip = in2Virtual;
#else
        const bool in1Skip = false;
        const bool in2Skip = false;
#endif

        auto inDevices = crosspad_pc::instance::audioEnabled()
                             ? enumerateAudioInputDevices()
                             : decltype(enumerateAudioInputDevices()){};
        // Restore a saved IN pick. New prefs store the UI label (a PipeWire
        // description); prefs written before that stored the raw RtAudio name.
        // Try the raw match first for back-compat, then resolve the label
        // through the same builder the dropdown uses.
        auto restoreInSlot = [&](PcAudioInput& in, int slot, const std::string& saved) {
            if (saved.empty() || in.isOpen()) return;
            if (std::find(inDevices.begin(), inDevices.end(), saved) != inDevices.end()) {
                in.begin(saved, engineRate);
                if (in.isOpen()) {
                    pc_platform_set_audio_input(slot, &in);
                    printf("[Audio] IN%d auto-connected: %s @ %u Hz\n", slot + 1,
                           in.getCurrentDeviceName().c_str(), in.getSampleRate());
                }
                return;
            }
            std::string lbl;
            if (appAudioInSelect(slot, saved, lbl))
                printf("[Audio] IN%d auto-connected: %s\n", slot + 1, lbl.c_str());
        };
        if (crosspad_pc::instance::audioEnabled()) {
            if (!in1Skip) restoreInSlot(pcAudioIn1, 0, s_devicePrefs.audioIn1);
            if (!in2Skip) restoreInSlot(pcAudioIn2, 1, s_devicePrefs.audioIn2);
        }
    }

#ifdef USE_PIPEWIRE
    // Make CrossPad IN 1/2 the system default sink so audio from other apps
    // flows into the mixer without manual routing. Only when the native PW
    // backend is active (input(0) != nullptr) and the pref allows it.
    {
        // Only the primary instance takes the desktop's default sink: a test
        // instance (CROSSPAD_INSTANCE / CROSSPAD_AUDIO) must leave it, and the
        // crash-recovery marker, alone.
        const bool pwMayTouchDefault = crosspad_pc::instance::defaultSinkTakeoverAllowed();
        const bool pwTakeoverWillRun = pwMayTouchDefault &&
                                       s_devicePrefs.pwTakeoverDefault &&
                                       s_virtualSinkManager &&
                                       s_virtualSinkManager->input(0) != nullptr;
        if (pwTakeoverWillRun) {
            // Crash recovery: a leftover pwPrevDefaultSink means the previous run
            // died before restore — that value, not the current default (which is
            // still our own sink), is what we must eventually restore.
            if (!s_devicePrefs.pwPrevDefaultSink.empty())
                s_pwGuard.setPreviousSink(s_devicePrefs.pwPrevDefaultSink);
            if (s_pwGuard.takeover(crosspad_pc::instance::nodeName("crosspad_vin1").c_str())) {
                setDevicePrefs([](DevicePreferences& p) { p.pwPrevDefaultSink = s_pwGuard.previousSink(); });
                saveDevicePrefs();
                printf("[Audio] system default sink -> CrossPad IN 1/2 (was: %s)\n",
                       s_devicePrefs.pwPrevDefaultSink.c_str());
            }
        } else if (pwMayTouchDefault && !s_devicePrefs.pwPrevDefaultSink.empty()) {
            // Takeover is NOT running this launch (pref off, or native PW backend
            // unavailable) but a previous run left a crash-recovery marker — the
            // configured default sink is still pointed at our virtual sink. Do a
            // one-shot restore of that stale marker so we don't strand the user's
            // default on crosspad_vin1. Only clear the marker on success; if the
            // daemon is unreachable, keep it and retry next launch.
            if (s_pwGuard.restoreStale(s_devicePrefs.pwPrevDefaultSink)) {
                printf("[Audio] restored stale default sink -> %s (no takeover)\n",
                       s_devicePrefs.pwPrevDefaultSink.c_str());
                setDevicePrefs([](DevicePreferences& p) { p.pwPrevDefaultSink.clear(); });
                saveDevicePrefs();
            }
        }
        // Taken over or not, the guard says from here on (a failed takeover
        // leaves the default real, and the route watch returns the outputs).
        s_takeoverPending = false;
        // An output put on the user's default sink above was created while
        // that was the default, so it follows the default -- now CrossPad's.
        // Re-open it before the module starts playing, while the default is
        // no longer that sink.
        routeWatchTick();
    }
#endif

}

void startTap(crosspad_pc::PcAudioModule& module, uint32_t sampleRate) {
#ifdef USE_PIPEWIRE
        // Expose OUT1 as a virtual source ("CrossPad Out") that OBS/DAWs can
        // capture directly. Attach as the module's aux stream (OUT1 tap) only
        // after the source connects; setAuxStream stores a non-owning pointer
        // read by the audio thread.
        if (crosspad_pc::instance::audioEnabled()) {
            if (s_pwSource.start(crosspad_pc::instance::nodeName("crosspad_out").c_str(),
                                 crosspad_pc::instance::description("CrossPad Out").c_str(),
                                 sampleRate)) {
                module.setAuxStream(&s_pwSource);
                printf("[Audio] OUT1 tap -> virtual source 'CrossPad Out' @ %u Hz\n",
                       sampleRate);
            } else {
                printf("[Audio] virtual source 'CrossPad Out' unavailable\n");
            }
        }
#endif
}

SlotView slotView(bool isOut, int slot) {
    std::lock_guard<std::mutex> lk(s_audioSelMutex);
    if (isOut) return {outputOf(slot).isOpen(), s_outOpen[slot].label};
    // The virtual sink the slot hears, or the device open on it, named as the
    // list names it.
    std::string label = s_inSink[slot];
    if (label.empty() && inputOf(slot).isOpen()) {
        label = inputOf(slot).getCurrentDeviceName();
        for (const auto& e : s_inUiCache)
            if (e.deviceName == label) { label = e.label; break; }
    }
    return {!label.empty(), label};
}

void checkHealth(crosspad_pc::PcAudioModule& module) {
    // Audio-health watchdog: every ~5 s look at each ring between two
    // clocks and say something ONLY when one ran dry, overflowed or had to
    // throw a backlog away since the last look.
    static uint32_t s_diagTick = 0;
    if (++s_diagTick % 300 == 0) {
        struct Edge { const char* name; uint64_t seen; };
        static Edge edges[] = {{"OUT1", 0}, {"OUT2", 0}, {"IN1", 0}, {"IN2", 0},
                               {"vin1", 0}, {"vin2", 0}};
        crosspad::AsyncResampler::Stats st[6] = {
            pcAudio.getBridgeStats(), pcAudio2.getBridgeStats(),
            pcAudioIn1.getBridgeStats(), pcAudioIn2.getBridgeStats()};
#if defined(USE_PIPEWIRE)
        if (s_virtualSinkManager) {
            for (int i = 0; i < 2; ++i) {
                auto* cap = dynamic_cast<crosspad_pc::PwVirtualSinkCapture*>(
                    s_virtualSinkManager->input(i));
                if (cap) st[4 + i] = cap->getBridgeStats();
            }
        }
#endif
        for (int i = 0; i < 6; ++i) {
            // A sink nothing reads (its input slot given to a device) drops
            // what plays into it; that is no fault.
            const uint64_t bad = st[i].underruns + st[i].resyncs
                               + (i < 4 ? st[i].droppedFrames : 0);
            if (bad > edges[i].seen) {
                const uint32_t cyc = module.diagCycles_.load();
                printf("[AudioHealth] %s underruns=%u short=%llu dropped=%llu resyncs=%u "
                       "drift=%+.0fppm fill=%.0f/%.0f | loop avg=%lluus max=%uus\n",
                       edges[i].name, st[i].underruns,
                       (unsigned long long)st[i].shortFrames,
                       (unsigned long long)st[i].droppedFrames, st[i].resyncs,
                       st[i].correctionPpm, st[i].fillFrames, st[i].targetFrames,
                       cyc ? (unsigned long long)(module.diagPeriodUsSum_.load() / cyc) : 0ULL,
                       module.diagPeriodUsMax_.load());
            }
            edges[i].seen = bad;
        }
    }
}

void shutdown(crosspad_pc::PcAudioModule& module) {
    // Nothing re-routes an output while the default and the sinks go away.
    routeWatchStop();

#ifdef USE_PIPEWIRE
    // Restore the user's original default sink and clear the crash-recovery
    // marker BEFORE tearing down our nodes — so a clean exit leaves no stale
    // pwPrevDefaultSink behind. Detach the aux stream (non-owning pointer read
    // by the audio thread) BEFORE stopping/destroying the source.
    s_pwGuard.restore();
    setDevicePrefs([&](DevicePreferences& p) { p.pwPrevDefaultSink.clear(); });
    saveDevicePrefs();
    module.setAuxStream(nullptr);
    s_pwSource.stop();
#endif

    // Order matters: unload the PulseAudio null-sink modules FIRST so they
    // don't leak into the user's system. In theory this should also sever
    // in-flight pa_simple_read() calls in our capture threads, but on PipeWire's
    // pulse shim the read can stay blocked indefinitely even after the module
    // goes away — so below we detach instead of join.
    if (s_virtualSinkManager) {
        s_virtualSinkManager->teardown();
    }

    // Non-blocking: the process is about to _Exit(0), so abandoning the
    // capture threads is preferable to hanging in a join(). No-op off-Linux.
    crosspad_pc::audio_platform::detachVirtualCaptureForShutdown();
    pcAudioIn1.end();
    pcAudioIn2.end();
#ifdef USE_PIPEWIRE
    // Tear down the shared pw_thread_loop LAST — after every proxy/stream that
    // lives on it (guard, source, native sink captures) is already stopped.
    crosspad_pc::PwContext::instance().shutdown();
#endif
}

} // namespace audio_devices
