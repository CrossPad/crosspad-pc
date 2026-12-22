/**
 * @file AudioDevices.cpp
 * @brief See AudioDevices.hpp.
 */

#include "AudioDevices.hpp"

#include "DevicePrefs.hpp"
#include "InstanceEnv.hpp"
#include "audio/OutputRoute.hpp"
#include "audio/PcAudioInput.hpp"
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

namespace platform  = crosspad_pc::audio_platform;
namespace instance  = crosspad_pc::instance;
namespace out_route = crosspad_pc::out_route;

namespace {

/// What an output plays into. An output is never left on a CrossPad sink: a
/// route that would follow such a default is replaced by a named real sink
/// (out_route::safeSinks), and the watch puts it back on its pick once that
/// works again.
struct Route {
    enum class Kind { None, Default, Device, Sink };
    Kind        kind = Kind::None;
    std::string id;     ///< Device: RtAudio device name. Sink: sink name.
    std::string label;  ///< what is shown
    /// Sink: it was the default sink when the stream was created. The sound
    /// server then makes the stream follow the default instead of the sink
    /// (PipeWire's pulse layer does), so it moves with the default after all.
    bool        viaDefault = false;

    bool same(const Route& o) const { return kind == o.kind && id == o.id; }
    bool followsDefault() const
    {
        return kind == Kind::Default || (kind == Kind::Device && playsIntoDefault(id))
            || (kind == Kind::Sink && viaDefault);
    }
    /// RtAudio devices that play into the system's default sink, wherever it is.
    static bool playsIntoDefault(const std::string& device)
    {
        return device.find("Default ALSA Device") != std::string::npos ||
               device.find("PulseAudio Sound Server") != std::string::npos;
    }
};

struct Out {
    PcAudioOutput device;
    Route wanted;   ///< the user's pick, what the preferences hold
    Route open;     ///< what plays: differs while the pick cannot
    /// A picked sink that is listed but would not open (one that never plays,
    /// an HDMI port with nothing on it): the watch does not go back to it
    /// until it has gone and come back, or every attempt would drop the output.
    std::string refusedSink;
    StreamRetry retry;
};

struct In {
    PcAudioInput device;
    std::string  virtualSink;   ///< the virtual sink it hears, as the list names it
    std::string  lost;          ///< a device that died, to open again when it is back
    StreamRetry  retry;
};

/// One line of the lists.
struct Entry {
    std::string label;
    std::string device;       ///< RtAudio device name, "" for a sink
    std::string sink;         ///< OUT: the sound server's sink. IN: the virtual sink's capture name
};

/* One lock for everything that opens, closes or lists: a pick runs on a worker
 * or the control port's thread, the watch on its own. */
std::mutex  s_lock;
Out         s_out[kSlots];
In          s_in[kSlots];
std::vector<Entry> s_outList, s_inList;   ///< as last shown
uint32_t    s_rate = 0;                   ///< the engine's
SlotChanged s_onChanged = nullptr;

/// The boot opens the outputs before the takeover runs; while it is still to
/// come, the default counts as CrossPad's already.
std::atomic<bool> s_takeoverPending{false};

#ifdef USE_VIRTUAL_AUDIO
std::unique_ptr<crosspad_pc::IVirtualSinkManager> s_sinks;
#endif
#ifdef USE_PIPEWIRE
crosspad_pc::PwDefaultSinkGuard s_guard;     ///< the default-sink takeover
crosspad_pc::PwVirtualSource    s_source;    ///< "CrossPad Out"
#endif

/* ── Lists ────────────────────────────────────────────────────────────── */

/// The devices with a stereo side, by name. A device is named, never
/// numbered: RtAudio numbers them per instance, so an id from here can mean
/// another device, or none, to the instance that opens it.
struct Probe {
    std::vector<std::string> outs, ins;
    Probe()
    {
        RtAudio rt;
        for (unsigned int id : rt.getDeviceIds()) {
            const RtAudio::DeviceInfo info = rt.getDeviceInfo(id);
            if (info.outputChannels >= 2) outs.push_back(info.name);
            if (info.inputChannels >= 2)  ins.push_back(info.name);
        }
        // ALSA does not probe a hardware device that is in use.
        for (const Out& o : s_out)
            if (o.open.kind == Route::Kind::Device) add(outs, o.open.id);
        for (const In& i : s_in)
            if (i.device.isOpen()) add(ins, i.device.getCurrentDeviceName());
    }
    static void add(std::vector<std::string>& to, const std::string& name)
    {
        if (!has(to, name)) to.push_back(name);
    }
    static bool has(const std::vector<std::string>& in, const std::string& name)
    {
        return std::find(in.begin(), in.end(), name) != in.end();
    }
};

/// The default sink is one of CrossPad's own (this run's takeover, or another
/// simulator's), so an output following it would play into a CrossPad input:
/// silence for the user and a feedback path.
bool defaultIsCrossPads()
{
#ifdef USE_PIPEWIRE
    if (s_guard.active() || s_takeoverPending.load()) return true;
#endif
    return out_route::isCrossPadSink(platform::currentDefaultSink());
}

/// A sink the sound server describes by a name RtAudio lists already: they
/// share a long word that identifies hardware.
bool listedByRtAudio(const std::string& description, const std::vector<std::string>& devices)
{
    static const std::set<std::string> kGeneric = {
        "HD-Audio", "Generic", "Output", "Stereo", "Default", "Server", "PulseAudio",
        "Device", "Analog", "Digital", "Family"
    };
    std::istringstream words(description);
    for (std::string w; words >> w;) {
        if (w.size() < 6 || kGeneric.count(w)) continue;
        for (const auto& d : devices)
            if (d.find(w) != std::string::npos) return true;
    }
    return false;
}

/// In an order that does not depend on the enumeration's: the list a client
/// shows and the one it picks from agree on positions.
void sortByLabel(std::vector<Entry>& entries)
{
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.label < b.label; });
}

void relist()
{
    const Probe found;

    s_outList.clear();
    const bool guard = defaultIsCrossPads();
    for (const auto& d : found.outs)
        if (!guard || !Route::playsIntoDefault(d)) s_outList.push_back({d, d, {}});
    // What RtAudio's backend misses: typically the motherboard's analog jack
    // and the active HDMI display.
    for (const auto& s : platform::outputSinkCandidates())
        if (!listedByRtAudio(s.description, found.outs)) s_outList.push_back({s.description, {}, s.name});
    sortByLabel(s_outList);

    s_inList.clear();
    const auto labels = platform::prettyInputLabels(found.ins);
    std::set<std::string> seen;   // the hw:, plughw: and sysdefault: aliases of one card
    for (size_t i = 0; i < found.ins.size(); ++i)
        if (seen.insert(labels[i]).second) s_inList.push_back({labels[i], found.ins[i], {}});
#ifdef USE_VIRTUAL_AUDIO
    if (s_sinks)
        for (const auto& v : s_sinks->list()) s_inList.push_back({v.displayName, {}, v.captureDeviceName});
#endif
    sortByLabel(s_inList);
}

/// The line called @p label (or whose device is, as older preferences name
/// it); listed anew when it is not there. A pick is resolved by name, never by
/// position: the list may have moved since it was shown.
const Entry* find(bool isOut, const std::string& label)
{
    const auto& entries = isOut ? s_outList : s_inList;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass) relist();
        for (const auto& e : entries)
            if (e.label == label || e.device == label) return &e;
    }
    return nullptr;
}

/* ── Outputs ──────────────────────────────────────────────────────────── */

bool sinkListed(const std::string& sink)
{
    for (const auto& s : platform::outputSinkCandidates())
        if (s.name == sink) return true;
    return false;
}

void close(Out& out)
{
    out.device.end();
    out.open = {};
}

/// Open exactly @p r. Refuses a sink that is not among the real ones the
/// server lists (gone, unplugged, a CrossPad sink), and a route that follows
/// the default while that is a CrossPad sink.
bool openExactly(Out& out, Route r)
{
    close(out);
    const uint32_t frames = out.device.getBufferSize();
    if (r.kind == Route::Kind::None) return false;
    if (r.kind == Route::Kind::Sink) {
        if (out_route::isCrossPadSink(r.id)) return false;
        bool listed = false;
        for (const auto& c : platform::outputSinkCandidates()) {
            if (c.name != r.id) continue;
            listed = true;
            if (r.label.empty()) r.label = c.description;
        }
        if (!listed) return false;
        r.viaDefault = r.id == platform::currentDefaultSink();
        if (!out.device.beginOnSink(r.id, s_rate, frames)) return false;
    } else {
        if (r.followsDefault() && defaultIsCrossPads()) return false;
        if (!out.device.begin(r.id, s_rate, frames)) return false;
        r.label = out.device.getCurrentDeviceName();
    }
    out.open = r;
    return true;
}

/// Open the slot's pick, or, when it cannot be used, the first real sink of
/// out_route::safeSinks that opens, then the system default if that is safe.
/// Says which in the log. False only when nothing opens.
bool openWanted(int slot)
{
    Out& out = s_out[slot];
    const Route& want = out.wanted;
    if (want.kind == Route::Kind::None) {
        close(out);
        return false;
    }
    if (openExactly(out, want)) {
        out.refusedSink.clear();
        return true;
    }
    if (want.kind == Route::Kind::Sink && sinkListed(want.id)) out.refusedSink = want.id;
    const std::string what = want.kind == Route::Kind::Default ? "the system default" : "'" + want.id + "'";
    const bool own = want.followsDefault() && defaultIsCrossPads();
    printf("[Audio] OUT%d: %s %s\n", slot + 1, what.c_str(),
           own ? "is CrossPad's own input, not following it" : "would not open");

    std::string userDefault;
#ifdef USE_PIPEWIRE
    if (s_guard.active()) userDefault = s_guard.previousSink();
#endif
    if (userDefault.empty()) userDefault = platform::currentDefaultSink();
    std::vector<std::string> real;
    for (const auto& s : platform::outputSinkCandidates()) real.push_back(s.name);
    for (const auto& c : out_route::safeSinks(userDefault, devicePrefs().pwPrevDefaultSink, real)) {
        if (want.kind == Route::Kind::Sink && c.sink == want.id) continue;
        if (openExactly(out, {Route::Kind::Sink, c.sink, {}})) {
            printf("[Audio] OUT%d -> sink '%s' (%s)\n", slot + 1, c.sink.c_str(), out_route::describe(c.why));
            return true;
        }
    }
    if (want.kind != Route::Kind::Default && openExactly(out, {Route::Kind::Default, {}, {}})) {
        printf("[Audio] OUT%d -> the system default (%s)\n", slot + 1, out.open.label.c_str());
        return true;
    }
    printf("[Audio] OUT%d: no output would open\n", slot + 1);
    return false;
}

void pickOut(int slot, const std::string& label)
{
    Out& out = s_out[slot];
    Route want;
    if (!label.empty()) {
        const Entry* e = find(true, label);
        if (!e) {
            printf("[Audio] OUT%d: '%s' is not on the list any more\n", slot + 1, label.c_str());
            return;
        }
        want = e->sink.empty() ? Route{Route::Kind::Device, e->device, e->label}
                               : Route{Route::Kind::Sink, e->sink, e->label};
    }
    if (!openExactly(out, want) && want.kind != Route::Kind::None) {
        printf("[Audio] OUT%d: '%s' refused, back to the previous output\n", slot + 1, label.c_str());
        openWanted(slot);
        return;
    }
    out.wanted = want;
    setDevicePrefs([&](DevicePreferences& p) {
        p.audioOut[slot]     = want.label;
        p.audioOutSink[slot] = want.kind == Route::Kind::Sink ? want.id : std::string{};
    });
    saveDevicePrefs();
}

/* ── Inputs ───────────────────────────────────────────────────────────── */

void pickIn(int slot, const std::string& label)
{
    In& in = s_in[slot];
    in.lost.clear();
    in.virtualSink.clear();
    pc_platform_set_audio_input(slot, nullptr);
    in.device.end();
    platform::stopVirtualCapture(slot);

    if (!label.empty()) {
        const Entry* e = find(false, label);
        crosspad::IAudioInput* heard = nullptr;
        if (e && !e->device.empty()) {
            if (in.device.begin(e->device, s_rate)) heard = &in.device;
        } else if (e) {
            heard = platform::startVirtualCapture(slot, e->sink, s_rate);
            if (heard) in.virtualSink = e->label;
        }
        if (!heard) {
            printf("[Audio] IN%d: '%s' would not open\n", slot + 1, label.c_str());
            return;
        }
        pc_platform_set_audio_input(slot, heard);
    }
    setDevicePrefs([&](DevicePreferences& p) { p.audioIn[slot] = label; });
    saveDevicePrefs();
}

/// The slot hears the virtual sink made for it: the point of the sinks is that
/// CrossPad is a system-wide mixer unless told otherwise. A native backend is
/// an input itself; the pactl one is captured by its monitor.
bool hearVirtualSink(int slot)
{
#ifdef USE_VIRTUAL_AUDIO
    if (!s_sinks) return false;
    const auto sinks = s_sinks->list();
    if ((size_t)slot >= sinks.size()) return false;
    crosspad::IAudioInput* in = s_sinks->input(slot);
    if (!in) in = platform::startVirtualCapture(slot, sinks[slot].captureDeviceName, s_rate);
    if (!in) return false;
    s_in[slot].virtualSink = sinks[slot].displayName;
    pc_platform_set_audio_input(slot, in);
    printf("[Audio] IN%d connected to virtual sink: %s\n", slot + 1, sinks[slot].displayName.c_str());
    return true;
#else
    (void)slot;
    return false;
#endif
}

SlotView viewLocked(bool isOut, int slot)
{
    if (isOut) return {s_out[slot].device.isOpen(), s_out[slot].open.label};
    std::string label = s_in[slot].virtualSink;
    if (label.empty() && s_in[slot].device.isOpen()) {
        label = s_in[slot].device.getCurrentDeviceName();
        for (const auto& e : s_inList)
            if (e.device == label) { label = e.label; break; }
    }
    return {!label.empty(), label};
}

void tell(bool isOut, int slot, const SlotView& now)
{
    if (s_onChanged) s_onChanged(isOut, slot, now);
}

/* ── The watch ────────────────────────────────────────────────────────── */

/// An output's turn: true when what it plays changed. A device that stopped
/// serving its stream is closed at once (a dead ALSA stream spins) and opened
/// again after a wait that doubles while it keeps dying. An output is taken
/// off a route that broke -- its sink went away (the server then moves the
/// stream to the default), or the default it follows became a CrossPad sink --
/// and put back on its pick once that works again.
bool watchOut(int slot, bool lookForDevices)
{
    Out& out = s_out[slot];
    const Route &want = out.wanted, &open = out.open;
    if (want.kind == Route::Kind::None) return false;
    const bool playing = open.kind != Route::Kind::None;
    if (playing && out.device.failed()) {
        printf("[Audio] OUT%d: '%s' stopped taking audio; closing it\n", slot + 1, open.label.c_str());
        close(out);
        out.retry.died();
        return true;
    }
    const bool broken = !playing ? out.retry.due()
                      : (open.followsDefault() && defaultIsCrossPads())
                        || (open.kind == Route::Kind::Sink && !sinkListed(open.id));
    bool back = false;
    if (playing && !open.same(want)) {
        if (want.kind == Route::Kind::Sink) {
            if (!sinkListed(want.id)) out.refusedSink.clear();
            else back = out.refusedSink != want.id;
        } else if (want.kind == Route::Kind::Device && !want.followsDefault()) {
            if (lookForDevices && out.retry.due() && Probe::has(Probe().outs, want.id)) {
                back = true;
                out.retry.wait();
            }
        } else {
            back = want.followsDefault() && open.kind == Route::Kind::Sink && !defaultIsCrossPads();
        }
    }
    if (!broken && !back) return false;
    printf("[Audio] OUT%d: %s\n", slot + 1,
           broken ? "its sink went away, the default it follows is CrossPad's, or it has none; re-routing"
                  : "its pick works again, going back to it");
    if (!openWanted(slot)) out.retry.died();
    return true;
}

/// An input's turn: closed when it died, opened again when it is back.
bool watchIn(int slot)
{
    In& in = s_in[slot];
    if (in.device.isOpen() && in.device.failed()) {
        in.lost = in.device.getCurrentDeviceName();
        printf("[Audio] IN%d: '%s' stopped giving audio; closing it\n", slot + 1, in.lost.c_str());
        in.device.end();
        in.retry.died();
        return true;
    }
    if (in.lost.empty() || !in.retry.due()) return false;
    if (!in.device.begin(in.lost, s_rate)) {
        in.retry.died();
        return false;
    }
    pc_platform_set_audio_input(slot, &in.device);
    in.lost.clear();
    return true;
}

void watchTick()
{
    static uint32_t s_tick = 0;
    ++s_tick;
    for (const bool isOut : {true, false}) {
        for (int slot = 0; slot < kSlots; ++slot) {
            SlotView now;
            {
                std::unique_lock<std::mutex> lk(s_lock, std::try_to_lock);
                if (!lk.owns_lock()) return;   // a pick is being applied
                if (!(isOut ? watchOut(slot, s_tick % 5 == 0) : watchIn(slot))) continue;
                now = viewLocked(isOut, slot);
            }
            tell(isOut, slot, now);
        }
    }
}

std::atomic<bool> s_watching{false};
std::atomic<bool> s_watchBusy{false};

void stopWatch()
{
    s_watching = false;
    while (s_watchBusy) std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

#ifdef USE_PIPEWIRE
/// CrossPad IN 1/2 as the system's default sink, so that other programs' sound
/// comes into the mixer by itself; or, when that is not wanted any more, the
/// default an earlier run died without restoring.
void takeOverDefault()
{
    const DevicePreferences prefs = devicePrefs();
    // A test instance leaves the default, and the crash-recovery marker, alone.
    if (instance::defaultSinkTakeoverAllowed()) {
        std::string before = prefs.pwPrevDefaultSink;
        if (prefs.pwTakeoverDefault && s_sinks && s_sinks->input(0)) {
            // Left over from a crash, it is what to restore: the current
            // default is still our own sink.
            if (!before.empty()) s_guard.setPreviousSink(before);
            // PipeWire (1.0.5) now and then answers no client for seconds when
            // it is asked for its registry while it takes in a new sink.
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            if (s_guard.takeover(instance::nodeName("crosspad_vin1").c_str())) {
                before = s_guard.previousSink();
                printf("[Audio] system default sink -> CrossPad IN 1/2 (was: %s)\n", before.c_str());
            }
        } else if (!before.empty() && s_guard.restoreStale(before)) {
            printf("[Audio] restored stale default sink -> %s (no takeover)\n", before.c_str());
            before.clear();
        }
        if (before != prefs.pwPrevDefaultSink) {
            setDevicePrefs([&](DevicePreferences& p) { p.pwPrevDefaultSink = before; });
            saveDevicePrefs();
        }
    }
    // Taken over or not, the guard says from here on.
    s_takeoverPending = false;
    // An output opened on the user's default sink was created while that was
    // the default, so it follows the default, now CrossPad's: open it again.
    if (s_guard.active()) watchTick();
}
#endif

} // namespace

/* ── Public ───────────────────────────────────────────────────────────── */

PcAudioOutput& output(int slot) { return s_out[slot].device; }

void setOnSlotChanged(SlotChanged cb) { s_onChanged = cb; }

void open(uint32_t engineRate)
{
    s_rate = engineRate;
    if (!instance::audioEnabled()) return;
    const DevicePreferences prefs = devicePrefs();
#ifdef USE_PIPEWIRE
    s_takeoverPending = instance::defaultSinkTakeoverAllowed() && prefs.pwTakeoverDefault &&
                        crosspad_pc::PwContext::instance().init();
#endif
    {
        std::lock_guard<std::mutex> lk(s_lock);
        for (int slot = 0; slot < kSlots; ++slot) {
            const std::string &name = prefs.audioOut[slot], &sink = prefs.audioOutSink[slot];
            s_out[slot].wanted = !sink.empty() ? Route{Route::Kind::Sink, sink, name}
                               : !name.empty() ? Route{Route::Kind::Device, name, name}
                                               : Route{Route::Kind::Default, {}, {}};
            openWanted(slot);
        }
#ifdef USE_VIRTUAL_AUDIO
        s_sinks = crosspad_pc::makeVirtualSinkManager();
        if (s_sinks && !s_sinks->setup(kSlots, engineRate))
            printf("[VirtSink] Virtual sinks not available: %s\n", s_sinks->errorHint().c_str());
#endif
        for (int slot = 0; slot < kSlots; ++slot)
            if (!hearVirtualSink(slot) && !prefs.audioIn[slot].empty()) pickIn(slot, prefs.audioIn[slot]);
    }
#ifdef USE_PIPEWIRE
    takeOverDefault();
#endif
}

void startTap(crosspad_pc::PcAudioModule& module)
{
#ifdef USE_PIPEWIRE
    if (!instance::audioEnabled()) return;
    if (s_source.start(instance::nodeName("crosspad_out").c_str(), instance::description("CrossPad Out").c_str(),
                       s_rate)) {
        module.setAuxStream(&s_source);
        printf("[Audio] OUT1 tap -> virtual source 'CrossPad Out' @ %u Hz\n", s_rate);
    } else {
        printf("[Audio] virtual source 'CrossPad Out' unavailable\n");
    }
#else
    (void)module;
#endif
}

Lists list()
{
    Lists names{{"(None)"}, {"(None)"}};
    if (!instance::audioEnabled()) return names;
    std::lock_guard<std::mutex> lk(s_lock);
    relist();
    for (const auto& e : s_outList) names.out.push_back(e.label);
    for (const auto& e : s_inList) names.in.push_back(e.label);
    return names;
}

bool pick(bool isOut, int slot, const std::string& label, std::string& shown)
{
    SlotView now;
    {
        std::lock_guard<std::mutex> lk(s_lock);
        if (isOut) pickOut(slot, label);
        else       pickIn(slot, label);
        now = viewLocked(isOut, slot);
    }
    tell(isOut, slot, now);
    shown = now.label;
    return now.connected;
}

bool pickIndex(bool isOut, int slot, int index, std::string& shown)
{
    std::string label;
    if (index > 0) {
        std::lock_guard<std::mutex> lk(s_lock);
        const auto& entries = isOut ? s_outList : s_inList;
        if ((size_t)index > entries.size()) {
            const SlotView now = viewLocked(isOut, slot);
            shown = now.label;
            return now.connected;
        }
        label = entries[index - 1].label;
    }
    return pick(isOut, slot, label, shown);
}

SlotView view(bool isOut, int slot)
{
    std::lock_guard<std::mutex> lk(s_lock);
    return viewLocked(isOut, slot);
}

/* Detached, so a process that ends without the shutdown is not stopped by a
 * joinable thread; stopWatch() waits for a tick in progress instead. */
void startWatch()
{
    if (!instance::audioEnabled() || s_watching.exchange(true)) return;
    std::thread([] {
        while (s_watching) {
            for (int i = 0; i < 20 && s_watching; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            s_watchBusy = true;
            if (s_watching) watchTick();
            s_watchBusy = false;
        }
    }).detach();
}

void checkHealth(const crosspad_pc::PcAudioModule& module)
{
    struct Ring { const char* name; crosspad::AsyncResampler::Stats now; bool dropsCount = true; };
    Ring rings[] = {{"OUT1", s_out[0].device.getBridgeStats()}, {"OUT2", s_out[1].device.getBridgeStats()},
                    {"IN1", s_in[0].device.getBridgeStats()},   {"IN2", s_in[1].device.getBridgeStats()},
                    // A sink nothing reads (its input slot given to a device)
                    // drops what plays into it; that is no fault.
                    {"vin1", {}, false}, {"vin2", {}, false}};
#ifdef USE_PIPEWIRE
    for (int i = 0; s_sinks && i < kSlots; ++i)
        if (auto* cap = dynamic_cast<crosspad_pc::PwVirtualSinkCapture*>(s_sinks->input(i)))
            rings[4 + i].now = cap->getBridgeStats();
#endif
    static uint64_t s_seen[6] = {};
    for (int i = 0; i < 6; ++i) {
        const auto& st = rings[i].now;
        const uint64_t bad = st.underruns + st.resyncs + (rings[i].dropsCount ? st.droppedFrames : 0);
        if (bad > s_seen[i]) {
            const uint32_t passes = module.diagCycles_.load();
            printf("[AudioHealth] %s underruns=%u short=%llu dropped=%llu resyncs=%u "
                   "drift=%+.0fppm fill=%.0f/%.0f | loop avg=%lluus max=%uus\n",
                   rings[i].name, st.underruns, (unsigned long long)st.shortFrames,
                   (unsigned long long)st.droppedFrames, st.resyncs, st.correctionPpm, st.fillFrames,
                   st.targetFrames, passes ? (unsigned long long)(module.diagPeriodUsSum_.load() / passes) : 0ULL,
                   module.diagPeriodUsMax_.load());
        }
        s_seen[i] = bad;
    }
}

void shutdown(crosspad_pc::PcAudioModule& module)
{
    // Nothing re-routes an output while the default and the sinks go away.
    stopWatch();
#ifdef USE_PIPEWIRE
    // The user's default sink back first, and the crash-recovery marker with
    // it. The module lets go of the tap before that is destroyed.
    s_guard.restore();
    setDevicePrefs([](DevicePreferences& p) { p.pwPrevDefaultSink.clear(); });
    saveDevicePrefs();
    module.setAuxStream(nullptr);
    s_source.stop();
#else
    (void)module;
#endif
#ifdef USE_VIRTUAL_AUDIO
    if (s_sinks) s_sinks->teardown();
#endif
    // The monitor captures' threads are left behind: on PipeWire's pulse shim
    // a read can stay blocked after its module went, and the process is about
    // to end.
    platform::detachVirtualCaptureForShutdown();
    for (In& in : s_in) in.device.end();
#ifdef USE_PIPEWIRE
    // Last: everything above lives on its loop.
    crosspad_pc::PwContext::instance().shutdown();
#endif
}

} // namespace audio_devices
