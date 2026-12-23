/**
 * @file Lockstep.cpp
 * @brief See Lockstep.hpp.
 */
#include "twin/Lockstep.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>

#include "crosspad_app.hpp"
#include "twin/Port.hpp"
#ifdef USE_AUDIO
#include "sequencer/PcSequencer.hpp"
#endif
#ifdef __EMSCRIPTEN__
#include "wasm/board/twin_board.h"
#endif
#include "crosspad/control/AppName.hpp"
#include "crosspad/live/BoardModel.hpp"
#include "crosspad/midi/MidiInputHandler.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/platform/IClock.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/protocol/Stm32MessageHandler.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad/sequencer/PatternSequencer.hpp"
#include "crosspad/song/ISongEngine.hpp"
#include "crosspad/status/CrosspadStatus.hpp"
#include "crosspad-gui/components/app_orchestrator.h"
#include "crosspad-gui/components/mode_overlay.h"
#include "crosspad-gui/components/nav_group.h"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/components/ui_toast.h"
#include "crosspad-gui/theme/crosspad_theme.h"
#include "crosspad-gui/design/cp_scale.h"
#include "crosspad-gui/styles/styles.h"
#include "crosspad-gui/twin/app_feed.h"
#include "crosspad-gui/twin/place.h"
#include "crosspad-gui/twin/twin_state.h"

extern crosspad::CrosspadStatus status;

namespace {

lv_indev_t* s_ptr = nullptr;     // the touch panel
lv_indev_t* s_enc = nullptr;     // the navigation encoder

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool sameApp(const std::string& a, const std::string& b) {
    return crosspad::control::appNameMatches(a.c_str(), b.c_str());
}

/* ── time ───────────────────────────────────────────────────────────────
 * lv_tick is ours. In lockstep it is the board's tick (plus s_k, which only
 * ever moves to keep it from going backwards: a board rebooted under a view
 * that stayed open); otherwise it follows this computer's clock. */
uint32_t s_now = 0;
bool     s_lock = false;               // the board's frames drive time and input
uint32_t s_k = 0;                      // our tick = board tick + s_k
uint32_t s_vouched = 0;                // latest board tick nothing may come before (board's)
double   s_vouchedAt = 0;              // ... and when it came
double   s_lastFrameAt = -1e9;         // ms of the last 09 frame
double   s_freeBase = 0;               // free run: ms ...
uint32_t s_freeTick = 0;               // ... at this tick
constexpr double kLockTimeoutMs = 1000;
/* The app in front draws from its feed (app_feed.h), not from its inputs:
 * time runs on between the clock frames, 20 ms apart, for even motion. */
double   s_feedAt = -1e9;
constexpr double kFeedAliveMs = 3000;
constexpr double kAheadMs = 40;

void free_run() {
    const uint32_t t = s_freeTick + (uint32_t)(now_ms() - s_freeBase);
    if ((int32_t)(t - s_now) > 0) s_now = t;
}
/* Something waiting for time to pass by reading the tick in a loop would wait
 * forever for a clock that only moves between loops: past this many reads
 * without a loop the tick creeps on by itself. */
uint32_t s_reads = 0;
uint32_t s_spins = 0;
bool     s_hold = false;               // holdAt()
uint32_t s_holdTick = 0;               // ... the board's
bool past_hold(uint32_t boardTick) { return s_hold && (int32_t)(boardTick - s_holdTick) > 0; }
uint32_t twin_tick(void) {
    if (!s_lock) { free_run(); return s_now; }
    if (++s_reads > 100000) {
        if (s_reads == 100001) {
            ++s_spins;
            printf("[twin] spinning on lv_tick in lockstep\n");
        }
        if ((s_reads & 63) == 0) ++s_now;
    }
    return s_now;
}

/* ── the indevs ───────────────────────────────────────────────────────── */
lv_indev_read_cb_t s_ptrOwn = nullptr, s_encOwn = nullptr;   // null in a view: no input of its own
bool s_viewOnly = false;

struct Touch { bool down; int32_t x, y; };
Touch s_touch{false, 0, 0};            // the board's sample being read
int32_t s_encDiff = 0;
bool s_encDown = false;
int32_t s_originX = 0, s_originY = 0;  // where the panel is on this display

void ptr_read(lv_indev_t* indev, lv_indev_data_t* d) {
    if (!s_lock) { if (s_ptrOwn) s_ptrOwn(indev, d); return; }
    d->state = s_touch.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    d->point.x = s_originX + CP_S(s_touch.x); d->point.y = s_originY + CP_S(s_touch.y);
}
void enc_read(lv_indev_t* indev, lv_indev_data_t* d) {
    if (!s_lock) { if (s_encOwn) s_encOwn(indev, d); return; }
    d->enc_diff = (int16_t)s_encDiff; s_encDiff = 0;
    d->state = s_encDown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void read_timers(bool run) {
    for (lv_indev_t* i : {s_ptr, s_enc}) {
        lv_timer_t* t = i ? lv_indev_get_read_timer(i) : nullptr;
        if (!t) continue;
        if (run) lv_timer_resume(t); else lv_timer_pause(t);
    }
}

/* ── lockstep frames ──────────────────────────────────────────────────── */
enum : uint8_t { F_TOUCH = 0, F_ENC = 1, F_PAD = 2, F_POWER = 3, F_HOST = 4, F_CLOCK = 5, F_LOST = 6, F_STATUS = 8, F_APP = 9 };
constexpr size_t kMaxWaiting = 4096;
struct Frame { uint8_t kind; uint32_t tick; uint8_t p[5]; std::string bytes; double at; };
std::deque<Frame> s_frames;            // to apply, in the board's order

/* What arrived since the last poll(), from the link's thread. */
std::mutex s_inMutex;
std::deque<Frame> s_inFrames;
std::deque<std::string> s_inChecks;
std::string s_settingsIn;              // fetched, applied by poll()
bool s_wantSettings = false;

struct Stats {
    uint32_t frames = 0, touch = 0, enc = 0, pad = 0, power = 0, host = 0, clock = 0, lost = 0;
    uint32_t lateMax = 0;              // ms a frame's tick was already behind the twin (must stay 0)
    uint32_t checks = 0, same = 0, late = 0;
    uint32_t dApp = 0, dCfg = 0, dHash = 0, dFocus = 0, dScroll = 0, dGeo = 0, dOvl = 0, fixPlace = 0;
    uint32_t fixApp = 0, fixCfg = 0, fixReopen = 0, fixFocus = 0, fixScroll = 0, gaveUp = 0;
    uint32_t inputs = 0;               // frames applied (touch, encoder, pad, power)
    uint32_t feeds = 0, feedsLost = 0; // an app's state taken; dropped for a missing piece
} s_st;
bool s_resync = false;
bool s_sameSources = true;
/* The board's wall clock (kind 8): boardTime() is that, moved on by lv_tick. */
time_t s_epoch = 0;
uint32_t s_epochTick = 0;
bool s_epochKnown = false;

/* An app's state in pieces: what has come of it, and how many are to come. */
std::string s_feed;
int s_feedLeft = -1;

/* From here on the board's tick is the clock, shifted only as far as it takes
 * never to go back. */
void anchor(uint32_t boardTick) { s_k = (int32_t)(s_now - boardTick) > 0 ? s_now - boardTick : 0; }

void enter_lock() {
    free_run();
    s_lock = true;
    anchor(s_frames.empty() ? s_vouched : s_frames.front().tick);
    s_touch = Touch{false, 0, 0}; s_encDiff = 0; s_encDown = false;
    read_timers(false);
    s_resync = true;
    crosspad_gui::app_feed::setFollowing(true);
    printf("[twin] lockstep with the board (tick %u, k %u)\n", (unsigned)s_vouched, (unsigned)s_k);
}
void leave_lock() {
    s_lock = false;
    s_freeBase = now_ms(); s_freeTick = s_now;
    read_timers(true);
    crosspad_gui::app_feed::setFollowing(s_viewOnly);
    printf("[twin] the board went quiet: running free\n");
}

/* A piece missing drops the whole: the app sends its state again soon. */
void take_feed(const Frame& f) {
    const int left = f.p[0];
    if (s_feedLeft >= 0 && left != s_feedLeft - 1) { ++s_st.feedsLost; s_feedLeft = -1; }
    if (s_feedLeft < 0) s_feed.clear();
    s_feed += f.bytes;
    s_feedLeft = left > 0 ? left : -1;
    if (left > 0) return;
    const std::string app = s_feed.c_str();   // up to its NUL
    if (app.size() >= s_feed.size()) { ++s_st.feedsLost; return; }
    auto here = [&] { return sameApp(app, twin::appName()); };
    if (!here()) twin::openApp(app, -1);
    if (!here() || !crosspad_gui::app_feed::deliver(reinterpret_cast<const uint8_t*>(s_feed.data()) + app.size() + 1,
                                                    s_feed.size() - app.size() - 1, f.tick + s_k)) return;
    ++s_st.feeds;
    // One that says its place as well sends only what its inputs leave out.
    if (!crosspad_gui::Place::here().size) s_feedAt = now_ms();
}

/* What a hand on the CrossPad brings up from here on is news again (kQuietMs). */
void byHand() {
    ++s_st.inputs;
    ui_toast_quiet(0);
}

void apply_frame(const Frame& f) {
    switch (f.kind) {
    case F_TOUCH:
        s_touch = Touch{f.p[0] != 0, (int32_t)((f.p[1] << 7) | f.p[2]), (int32_t)((f.p[3] << 7) | f.p[4])};
        ++s_st.touch; byHand();
        lv_indev_read(s_ptr);
        break;
    case F_ENC:
        s_encDown = f.p[0] != 0; s_encDiff = (int32_t)f.p[1] - 64;
        crosspad_app_show_knob((int)s_encDiff, s_encDown);
        ++s_st.enc; byHand();
        lv_indev_read(s_enc);
        break;
    case F_PAD:
        ++s_st.pad; byHand();
        if (f.p[0] < 16) {
            if (f.p[1]) crosspad::getPadManager().handlePadPress(f.p[0], f.p[1]);
            else        twin::padRelease(f.p[0]);
        }
        break;
    case F_POWER:
        ++s_st.power; byHand();
        if (f.p[0]) crosspad_gui::powerToggleQuickSettings(); else crosspad_gui::powerBack();
        break;
    case F_HOST: {
        /* A USB host's message, dispatched where the board's MIDI task does
         * (platform-idf midiCallbacks.cpp). */
        ++s_st.host; ++s_st.inputs;
        const auto* m = reinterpret_cast<const uint8_t*>(f.bytes.data());
        const size_t n = f.bytes.size();
        // The packing carries 8 bits, MIDI data has 7: notes index tables of 128.
        if (n < 2 || m[0] < 0x80 || m[1] > 0x7F || (n > 2 && m[2] > 0x7F)) break;
        const uint8_t ch = m[0] & 0x0F;
        auto& in = crosspad::getMidiInputHandler();
        switch (m[0] & 0xF0) {
        case 0x90: if (n >= 3) in.handleNoteOn(ch, m[1], m[2]); break;
        case 0x80: if (n >= 3) in.handleNoteOff(ch, m[1], m[2]); break;
        case 0xB0: if (n >= 3) in.handleSampleControlChange(ch, m[1], m[2]); break;
        case 0xA0: if (n >= 3) in.handleAftertouch(ch, m[1], m[2]); break;
        case 0xE0: if (n >= 3) in.handleSamplePitchBend(ch, (int16_t)((m[1] | (m[2] << 7)) - 8192)); break;
        case 0xC0: in.handleSampleProgramChange(ch, m[1]); break;
        case 0xF0:
            if (auto* h = crosspad::getPlatformServices().stm32MessageHandler) h->handleMessage(m, (unsigned)n);
            break;
        }
        break;
    }
    case F_STATUS: {
        /* The board's telemetry, at the tick it moved (twin_mirror.h kind 8). */
        const auto* p = reinterpret_cast<const uint8_t*>(f.bytes.data());
        if (f.bytes.size() < 16) break;
        auto get7 = [p](int at, int n) { uint64_t v = 0; for (int i = 0; i < n; ++i) v = (v << 7) | p[at + i]; return v; };
        status.batteryPct = p[0] == 127 ? (int8_t)-1 : (int8_t)p[0];
        status.stm32.chargingStatus = p[1] & 1; status.stm32.sdDetected = (p[1] >> 1) & 1;
        status.hostSeenUs = (p[1] & 4) ? (crosspad::getClock().getTimeUs() | 1) : 0;
        status.fwUpdateAvailable = (p[1] >> 3) & 1;
        status.bluetoothActive = (p[1] >> 4) & 1; status.bluetoothConnected = (p[1] >> 5) & 1;
        status.wifiConnected = (p[1] >> 6) & 1;
        status.hostCpuPct = p[2];
        status.hostRamUsedMb = (uint32_t)get7(3, 3); status.hostRamTotalMb = (uint32_t)get7(6, 3);
        status.hostDawsInstalled = p[9]; status.hostDawsRunning = p[10];
        s_epoch = (time_t)get7(11, 5); s_epochTick = f.tick + s_k; s_epochKnown = true;
        break;
    }
    case F_APP: take_feed(f); break;
    case F_LOST:
        ++s_st.lost;
        s_resync = true;
        break;
    default: break;
    }
}

/* ── the safety net ─────────────────────────────────────────────────────── */
struct Desc {
    std::string app, cfg, focus, ring, scroll;
    unsigned long hash = 0, geo = 0, ovl = 0;
    bool ok = false;
};

std::string field(const char* s, const char* key) {
    const char* p = strstr(s, key);
    if (!p) return "";
    p += strlen(key);
    const char* e = p;
    while (*e && *e != ' ' && *e != '\r' && *e != '\n') ++e;
    return std::string(p, e - p);
}
Desc parse(const char* s) {
    Desc d;
    d.app = field(s, " app="); d.cfg = field(s, " cfg="); d.focus = field(s, " focus="); d.ring = field(s, " ring="); d.scroll = field(s, " scroll=");
    d.hash = strtoul(field(s, " hash=").c_str(), nullptr, 16);
    d.geo = strtoul(field(s, " geo=").c_str(), nullptr, 16);
    d.ovl = strtoul(field(s, " ovl=").c_str(), nullptr, 16);
    d.ok = !d.app.empty() && !d.focus.empty();
    return d;
}
using crosspad_gui::nav_group;
lv_obj_t* lcd_root() { lv_obj_t* a = crosspad_app_container(); return a ? lv_obj_get_parent(a) : nullptr; }

/* The board's telemetry (TWIN_STATE st=, lvl=): what the status bar and the
 * drawer show that no input decides. Taken as it comes, every check. */
bool s_heapKnown = false;
uint8_t s_ramPct = 0, s_psramPct = 0;
bool s_arKnown = false, s_stmConfig = false;
#ifdef __EMSCRIPTEN__
bool s_realBoard = true;
#else
bool s_realBoard = false;
#endif
crosspad_gui::AudioRouteState s_ar{};
std::string s_boardSong;                // the project open on the board's card ("" unknown)
bool s_songPending = false;             // asked the twin's engine to open it
/* The settings: when the board's set= hash stays apart from the twin's, the
 * page fetches them (TWIN_SETTINGS) and they are loaded here. */
int s_setApart = 0;

std::string unescape(const std::string& v) {
    std::string o;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '%' && i + 2 < v.size()) { o += (char)strtol(v.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else o += v[i];
    }
    return o;
}
std::string twin_song() {
    auto* se = crosspad::getPlatformServices().songEngine;
    if (!se) return "";
    std::lock_guard<std::recursive_mutex> g(se->songMutex());
    return se->song().name;
}

void take_telemetry(const char* reply) {
    unsigned V = 0, R = 0, B = 0;
    auto* cfg = crosspad::CrosspadSettings::getInstance();
    if (cfg && sscanf(field(reply, " lvl=").c_str(), "V%uR%uB%u", &V, &R, &B) == 3) {
        cfg->masterFX.outVolumeCodec[0][0] = (uint8_t)V; cfg->RGBbrightness = (uint8_t)R; cfg->LCDbrightness = (uint8_t)B;
    }
    int b = 0, c = 0, sd = 0, h = 0, u = 0, a = 0, n = 0, w = 0;
    unsigned m = 0, p = 0;
    if (sscanf(field(reply, " st=").c_str(), "b%dc%ds%dh%du%da%dn%dw%dm%up%u", &b, &c, &sd, &h, &u, &a, &n, &w, &m, &p) == 10) {
        s_ramPct = (uint8_t)m; s_psramPct = (uint8_t)p; s_heapKnown = true;   // the rest rides the stream (kind 8)
    }
    unsigned r8[8];
    int have = 0, sc = 0;
    if (sscanf(field(reply, " ar=").c_str(), "%d,%u,%u,%u,%u,%u,%u,%u,%u", &have, &r8[0], &r8[1], &r8[2], &r8[3], &r8[4],
               &r8[5], &r8[6], &r8[7]) == 9) {
        s_arKnown = have != 0;
        s_ar = crosspad_gui::AudioRouteState{(uint8_t)r8[0], {(uint8_t)r8[1], (uint8_t)r8[2]}, {(uint8_t)r8[3], (uint8_t)r8[4]},
                                             {(uint8_t)r8[5], (uint8_t)r8[6]}, (uint8_t)r8[7]};
    }
    if (sscanf(field(reply, " sc=").c_str(), "%d", &sc) == 1) s_stmConfig = sc != 0;
#ifdef __EMSCRIPTEN__   /* its Settings and Firmware apps are the board's own */
    const std::string ble = field(reply, " ble=");
    if (!ble.empty()) {
        const size_t c = ble.find(',');
        twin_board_set_ble(ble.substr(0, c).c_str(), c == std::string::npos ? "" : ble.substr(c + 1).c_str());
    }
    const std::string imu = field(reply, " imu=");
    if (!imu.empty()) twin_board_set_imu((uint32_t)strtoul(imu.c_str(), nullptr, 10));
#endif
    const std::string fwl = field(reply, " fwl=");
    if (!fwl.empty()) snprintf(status.fwLatest, sizeof status.fwLatest, "%s", fwl == "-" ? "" : fwl.c_str());
    auto* cfgs = crosspad::CrosspadSettings::getInstance();
    const std::string set = field(reply, " set=");
    if (cfgs && !set.empty()) {
        char mine[12];
        snprintf(mine, sizeof mine, "%08lx", (unsigned long)twin_state::settings_hash(*cfgs));
        s_setApart = set == mine ? 0 : s_setApart + 1;
        std::lock_guard<std::mutex> g(s_inMutex);
        if (s_setApart >= 2 && s_settingsIn.empty()) s_wantSettings = true;
    }
    // The song project: opened here too, and a screen showing it rebuilt once it is.
    const std::string song = field(reply, " song=");
    if (!song.empty() && song != "-" && !crosspad::live::boardModel().live()) {
        s_boardSong = unescape(song);
        auto* se = crosspad::getPlatformServices().songEngine;
        const std::string cur = twin_song();
        if (se && cur != s_boardSong && !s_songPending) {
            printf("[twin] opening the board's song '%s' (here '%s')\n", s_boardSong.c_str(), cur.c_str());
            s_songPending = se->requestOpen(s_boardSong);
        } else if (se && s_songPending && cur == s_boardSong && se->openState() == crosspad::SongOpState::Ready) {
            s_songPending = false;
            const std::string app = twin::appName();
            if (app != "-") { crosspad_app_go_home(); twin::openApp(app, -1); }
        }
    }
}

constexpr long kMaxScroll = 1000000;   // px of a list; far from what a UI scale could overflow

void fix_scroll(const std::string& board, const std::string& twin) {
    lv_obj_t* root = lcd_root();
    lv_obj_t* ovl = crosspad_gui::getOverlayParent();
    // the board's offsets, and back to 0 for what only the twin has scrolled
    auto each = [](const std::string& list, auto fn) {
        if (list == "-") return;
        size_t at = 0;
        while (at < list.size()) {
            size_t e = list.find(',', at);
            if (e == std::string::npos) e = list.size();
            const std::string it = list.substr(at, e - at);
            long x = 0, y = 0;
            const size_t c1 = it.find(':'), c2 = it.find(':', c1 + 1);
            if (c1 != std::string::npos && c2 != std::string::npos) {
                x = std::clamp(strtol(it.c_str() + c1 + 1, nullptr, 10), -kMaxScroll, kMaxScroll);
                y = std::clamp(strtol(it.c_str() + c2 + 1, nullptr, 10), -kMaxScroll, kMaxScroll);
                fn(it.substr(0, c1), x, y);
            }
            at = e + 1;
        }
    };
    each(twin, [&](const std::string& path, long, long) {
        if (board.find(path + ":") == std::string::npos)
            if (lv_obj_t* o = twin_state::obj_at(root, ovl, path.c_str())) lv_obj_scroll_to(o, 0, 0, LV_ANIM_OFF);
    });
    each(board, [&](const std::string& path, long x, long y) {
        if (lv_obj_t* o = twin_state::obj_at(root, ovl, path.c_str())) lv_obj_scroll_to(o, CP_S((int32_t)x), CP_S((int32_t)y), LV_ANIM_OFF);
    });
}

/* A difference is only acted on when it held across two checks with the board
 * standing still in between and no input applied here: mid-animation, or a
 * check answered a moment before a frame the twin has already applied, is
 * not a desync. A lost frame or a fresh lockstep acts at once. */
Desc s_prevBoard;
bool s_prevDiff = false;
/* A difference is looked at again soon, not at the next second's check. */
constexpr double kAgainMs = 300;
constexpr uint32_t kQuietMs = 4000;      // an app this side opened late: what it tells on opening is old news
double s_againAt = 0;
std::string s_fixKey;
int s_fixTries = 0;
uint32_t s_prevInputs = 0;

void check(const Desc& b, uint32_t boardTick) {
    const Desc t = parse(twin::state().c_str());
    ++s_st.checks;
    if ((int32_t)(s_now - (boardTick + s_k)) > 0) ++s_st.late;
    // An app that sends its state is put right by that, whatever its widgets.
    if (now_ms() - s_feedAt < kFeedAliveMs && sameApp(b.app, t.app)) {
        ++s_st.same;
        s_resync = false;
        return;
    }
    const bool dApp = !sameApp(b.app, t.app);
    const bool dCfg = !b.cfg.empty() && b.cfg != t.cfg;
    const bool dHash = s_sameSources && b.hash != t.hash, dFocus = b.focus != t.focus || (!b.ring.empty() && b.ring != t.ring), dScroll = b.scroll != t.scroll;
    const bool dGeo = b.geo != t.geo, dOvl = b.ovl != t.ovl;
    s_st.dApp += dApp; s_st.dCfg += dCfg; s_st.dHash += dHash; s_st.dFocus += dFocus; s_st.dScroll += dScroll;
    s_st.dGeo += dGeo; s_st.dOvl += dOvl;
    const bool diff = dApp || dCfg || dHash || dFocus || dScroll;
    if (!diff) ++s_st.same;

    const bool still = s_prevBoard.ok && s_prevBoard.app == b.app && s_prevBoard.cfg == b.cfg && s_prevBoard.hash == b.hash &&
                       s_prevBoard.focus == b.focus && s_prevBoard.ring == b.ring && s_prevBoard.scroll == b.scroll;
    const bool act = diff && (s_resync || (s_prevDiff && still && s_st.inputs == s_prevInputs));
    s_prevBoard = b; s_prevDiff = diff; s_prevInputs = s_st.inputs;
    if (!act) {
        if (!diff) { s_resync = false; s_fixKey.clear(); }
        else s_againAt = now_ms() + kAgainMs;
        return;
    }
    s_resync = false;

    /* The same fix for the same board screen, made twice already and still
     * apart: the twin cannot get there this way; counted, not repeated. */
    const std::string key = b.app + b.cfg + std::to_string(b.hash) + b.focus + b.ring + b.scroll + "|" + t.app + t.cfg +
                            std::to_string(t.hash) + t.focus + t.ring + t.scroll;
    if (key == s_fixKey && ++s_fixTries > 2) { if (s_fixTries == 3) ++s_st.gaveUp; return; }
    if (key != s_fixKey) { s_fixKey = key; s_fixTries = 1; }

    if (dCfg) {
        unsigned L = 0, T = 0, Q = 0, P = 0;
        if (sscanf(b.cfg.c_str(), "L%uT%uQ%uP%u", &L, &T, &Q, &P) == 4 && L <= (unsigned)crosspad::LauncherStyle::Pads) {
            auto* cfg = crosspad::CrosspadSettings::getInstance();
            printf("[twin] correct: settings %s -> %s\n", t.cfg.c_str(), b.cfg.c_str());
            ++s_st.fixCfg;
            const bool theme = cfg->themeColorIndex != T;
            cfg->launcherStyle = (crosspad::LauncherStyle)L; cfg->themeColorIndex = (uint8_t)T;
            cfg->quickSettingsEnabled = Q != 0; cfg->perfStatsFlags = (uint8_t)P;
            if (theme) reinitStyles();
            crosspad_app_go_home();                    // rebuilt from them
            if (b.app != "-") twin::openApp(b.app, -1);
            return;
        }
    }
    if (dApp) {
        printf("[twin] correct: app %s -> %s\n", t.app.c_str(), b.app.c_str());
        ++s_st.fixApp;
        twin::openApp(b.app, -1);
        return;                                        // the rest is checked on the new screen
    }
    if (dFocus) {
        lv_group_t* g = nav_group();
        std::string path = b.focus;
        const bool edit = !path.empty() && path.back() == 'e';
        if (edit) path.pop_back();
        lv_obj_t* o = twin_state::obj_at(lcd_root(), crosspad_gui::getOverlayParent(), path.c_str());
        printf("[twin] correct: focus %s/%s -> %s/%s%s\n", t.focus.c_str(), t.ring.c_str(), b.focus.c_str(), b.ring.c_str(),
               o && g ? "" : " (not found)");
        if (o && g) {
            ++s_st.fixFocus;
            lv_group_focus_obj(o);
            lv_group_set_editing(g, edit);
            if (b.ring == "1")      lv_obj_add_state(o, LV_STATE_FOCUS_KEY);    // no encoder did it here
            else if (b.ring == "0") lv_obj_remove_state(o, LV_STATE_FOCUS_KEY);
        }
    }
    if (dScroll || dFocus) {
        printf("[twin] correct: scroll %s -> %s\n", t.scroll.c_str(), b.scroll.c_str());
        ++s_st.fixScroll;
        fix_scroll(b.scroll, t.scroll);
    }
    if (dHash && !dFocus && !dScroll) {
        printf("[twin] correct: %s rebuilt (tree %08lx, board %08lx)\n", b.app.c_str(), t.hash, b.hash);
        ++s_st.fixReopen;
        crosspad_app_go_home();
        if (b.app != "-") twin::openApp(b.app, -1);
        return;
    }
}

/* ── where the board's app is (crosspad-gui twin/place.h) ───────────────── */

/* The replayed input gets there by itself, a moment before or after the board
 * says so: a difference counts once it has lasted. One that no fix closes is
 * tried a few times, and again when either side moves. */
constexpr double kPlaceMs = 250;
constexpr int kPlaceTries = 4;
constexpr double kPlaceAgainMs = 1000;
bool s_placeNow = false;                 // this side has just built the app again
bool s_wantReopen = false;

void follow_place() {
    static crosspad::live::Place there, was;
    static uint32_t tick = 0, seen = 0, inputs = 0;
    static double since = 0, triedAt = 0;
    static int tries = 0;
    static bool apart = false;
    const auto& board = crosspad::live::boardModel();
    if (!s_viewOnly || s_hold || !board.has(crosspad::live::Section::Place)) { apart = false; return; }
    if (const uint32_t rev = board.revision(crosspad::live::Section::Place); rev != seen) {
        seen = rev;
        there = board.place(tick);
        apart = false;
    }
    // Not before this side's clock is there: 28 bits of the board's.
    if ((int32_t)(((s_now - s_k) - tick) << 4) < 0) return;
    if (now_ms() - s_feedAt < kFeedAliveMs) { apart = false; return; }     // drawn from its feed
    if (s_touch.down || s_encDown) { apart = false; return; }
    if (s_wantReopen) {
        s_wantReopen = false;
        const std::string app = crosspad_gui::Place::here().app;
        if (!app.empty()) {
            printf("[twin] %s again, with what has come\n", app.c_str());
            crosspad_app_go_home();
            if (s_viewOnly) ui_toast_quiet(kQuietMs);
            if (app != there.app || !crosspad_gui::Place::open(there)) twin::openApp(app, -1);
            s_placeNow = true;
        }
    }
    const crosspad::live::Place mine = crosspad_gui::Place::here();
    if (mine == there) { apart = false; return; }
    const double now = now_ms();
    if (!apart || s_st.inputs != inputs || mine != was) {
        if (!apart || s_st.inputs != inputs) { since = now; tries = 0; triedAt = 0; }
        apart = true; inputs = s_st.inputs; was = mine;
    }
    if ((now - since < kPlaceMs && !s_placeNow) || tries >= kPlaceTries || (triedAt > 0 && now - triedAt < kPlaceAgainMs)) return;
    triedAt = now;
    s_placeNow = false;
    bool done = true;
    if (mine.app != there.app) {
        if (s_viewOnly) ui_toast_quiet(kQuietMs);
        if (!crosspad_gui::Place::open(there)) twin::openApp(there.app.empty() ? "-" : there.app, -1);
    } else {
        done = crosspad_gui::Place::go(there);
    }
    // One that has no such place yet waits for what it is about (a song, a kit) and costs nothing.
    if (done) ++tries;
    ++s_st.fixPlace;
    s_resync = true;                                   // focus and scroll at once, by the next check
    if (done) printf("[twin] place: %s -> %s\n", mine.app.empty() ? "home" : mine.app.c_str(), there.app.empty() ? "home" : there.app.c_str());
}

}  // namespace

namespace twin {

void attach(lv_indev_t* pointer, lv_indev_t* encoder, bool viewOnly) {
    s_ptr = pointer; s_enc = encoder; s_viewOnly = viewOnly;
    if (s_ptr) { if (!viewOnly) s_ptrOwn = lv_indev_get_read_cb(s_ptr); lv_indev_set_read_cb(s_ptr, ptr_read); }
    if (s_enc) { if (!viewOnly) s_encOwn = lv_indev_get_read_cb(s_enc); lv_indev_set_read_cb(s_enc, enc_read); }
    crosspad_gui::app_feed::setFollowing(viewOnly);
    s_now = lv_tick_get();
    s_freeBase = now_ms(); s_freeTick = s_now;
    lv_tick_set_cb(twin_tick);
}
void setOrigin(int32_t x, int32_t y) { s_originX = x; s_originY = y; }
void setSameSources(bool same) { s_sameSources = same; }

void frame(const uint8_t* d, size_t len) {
    if (len < 10 || len > kMaxMessage || d[0] != 0xF0 || d[1] != 0x7D || d[2] != 0x1F || d[3] != 0x09) return;
    Frame f{};
    f.kind = d[4];
    f.tick = ((uint32_t)d[5] << 21) | ((uint32_t)d[6] << 14) | ((uint32_t)d[7] << 7) | d[8];
    f.at = now_ms();
    for (size_t i = 0; i < 5 && 9 + i < len - 1; ++i) f.p[i] = d[9 + i];
    if (f.kind == F_HOST || f.kind == F_APP) {                // 7-bit groups back to bytes
        for (size_t i = f.kind == F_APP ? 10 : 9; i < len - 1;) {
            const uint8_t hi = d[i++];
            for (int k = 0; k < 7 && i < len - 1; ++k) f.bytes += (char)(d[i++] | (((hi >> k) & 1) << 7));
        }
    }
    if (f.kind == F_STATUS) f.bytes.assign(reinterpret_cast<const char*>(d + 9), len - 10);
    std::lock_guard<std::mutex> g(s_inMutex);
    if (s_inFrames.size() < kMaxWaiting) s_inFrames.push_back(std::move(f));   // more: this side stands still
}
void check(const std::string& reply) {
    std::lock_guard<std::mutex> g(s_inMutex);
    if (s_inChecks.size() < 16) s_inChecks.push_back(reply);
}
bool wantSettings() {
    std::lock_guard<std::mutex> g(s_inMutex);
    return s_wantSettings;
}
void settings(const std::string& text) {
    std::lock_guard<std::mutex> g(s_inMutex);
    s_wantSettings = false;
    if (!text.empty()) s_settingsIn = text;
}

bool poll() {
    s_reads = 0;
    std::deque<Frame> frames;
    std::deque<std::string> checks;
    std::string settingsIn;
    {
        std::lock_guard<std::mutex> g(s_inMutex);
        frames.swap(s_inFrames);
        checks.swap(s_inChecks);
        settingsIn.swap(s_settingsIn);
    }
    for (Frame& f : frames) {
        // Frames arrive in the board's tick order: each one vouches for its tick.
        s_lastFrameAt = f.at;
        if (++s_st.frames == 1 || (int32_t)(f.tick - s_vouched) > 0 || (int32_t)(s_vouched - f.tick) > 10000) {
            s_vouched = f.tick;
            s_vouchedAt = f.at;
        }
        if (f.kind == F_CLOCK) ++s_st.clock; else s_frames.push_back(std::move(f));
    }

    const bool fresh = now_ms() - s_lastFrameAt <= kLockTimeoutMs;
    if (s_lock && !fresh) leave_lock();
    if (!s_lock && fresh) enter_lock();
    // A board that rebooted under an open view starts its ticks again.
    if (s_lock && (int32_t)(s_now - (s_vouched + s_k)) > 10000) {
        anchor(s_frames.empty() ? s_vouched : s_frames.front().tick);
        s_resync = true;
    }

    if (s_lock) {
        // Everything the board has vouched for, in its order, each at its tick.
        while (!s_frames.empty() && !past_hold(s_frames.front().tick)) {
            const Frame f = s_frames.front();
            s_frames.pop_front();
            const uint32_t t = f.tick + s_k;
            if ((int32_t)(t - s_now) > 0) {
                s_now = t;
                lv_timer_handler();                     // what was due before this read
            } else if ((int32_t)(s_now - t) > 0 && (uint32_t)(s_now - t) > s_st.lateMax) {
                s_st.lateMax = s_now - t;
            }
            apply_frame(f);
        }
        uint32_t t = s_vouched + s_k;
        if (now_ms() - s_feedAt < kFeedAliveMs) t += (uint32_t)std::min(now_ms() - s_vouchedAt, kAheadMs);
        if (past_hold(t - s_k)) t = s_holdTick + s_k;
        if ((int32_t)(t - s_now) > 0) s_now = t;
    }
    if (!settingsIn.empty()) {
        auto* cfg = crosspad::CrosspadSettings::getInstance();
        const uint8_t theme = cfg ? cfg->themeColorIndex : 0;
        if (cfg && twin_state::settings_apply(*cfg, settingsIn)) {
            printf("[twin] took the board's settings (%u bytes)\n", (unsigned)settingsIn.size());
            if (cfg->themeColorIndex != theme) reinitStyles();
            const std::string app = appName();
            crosspad_app_go_home();                    // rebuilt from them
            if (app != "-") openApp(app, -1);
        }
        s_setApart = 0;
    }
    for (const std::string& reply : checks) {
        const Desc d = parse(reply.c_str());
        if (!s_lock || !d.ok) continue;
        take_telemetry(reply.c_str());
        ::check(d, (uint32_t)strtoul(field(reply.c_str(), "tick=").c_str(), nullptr, 10));
    }
    if (s_lock) follow_place();
    return s_lock;
}
void reopen() { s_wantReopen = true; }
bool wantCheck() {
    if (!s_lock) return false;
    const bool again = s_againAt > 0 && now_ms() >= s_againAt;
    if (again) s_againAt = 0;
    return s_resync || again;
}
bool locked() { return s_lock; }

/* Put the twin where the board is: the same launcher look and the same app
 * (by name, as the board's UI_STATE reports it; "-" is the launcher). The
 * board's own APP_START path: the orchestrator's onAppSelected. */
void openApp(const std::string& app, int launcher) {
    auto* cfg = crosspad::CrosspadSettings::getInstance();
    bool rebuild = false;
    if (cfg && launcher >= 0 && (int)cfg->launcherStyle != launcher) {
        cfg->launcherStyle = (crosspad::LauncherStyle)launcher;
        rebuild = true;
    }
    if (rebuild) crosspad_app_go_home();
    // An app on screen that never started (the Sampler's kit list comes before it) is
    // nobody's: it goes with everything else. A running one makes way for the next.
    const std::string cur = appName();
    const bool halfOpen = cur == "-" && crosspad_gui::AppOrchestrator::getInstance().getForegroundApp();
    if (app == "-" || app.empty() || halfOpen) crosspad_gui::mode_overlay_go_home();
    if (app == "-" || app.empty() || (sameApp(cur, app) && !rebuild)) return;
    for (const auto& a : crosspad_gui::AppOrchestrator::getInstance().getApps()) {
        if (!a || !sameApp(a->getName(), app)) continue;
        printf("[twin] following the board into %s\n", a->getName());
        if (s_viewOnly) ui_toast_quiet(kQuietMs);
        crosspad_gui::mode_overlay_open_app(a->getName());
        return;
    }
    printf("[twin] no app '%s' here\n", app.c_str());
}

std::string appName() {
    auto* running = crosspad_gui::AppOrchestrator::getInstance().getRunningApp();
    return running && running->isStarted() ? running->getName() : "-";
}

/* As the board's midiCallbacks.cpp has it: the sequencer hears the release
 * first (how long a note was held is part of the take), then the pads. The
 * press side is the pad manager's input tap (PcSequencer.cpp). */
void padRelease(uint8_t pad) {
#ifdef USE_AUDIO
    getSequencer().noteOut(pad);
#endif
    crosspad::getPadManager().handlePadRelease(pad);
}

void holdAt(uint32_t boardTick) { s_hold = true; s_holdTick = boardTick; }
/* Vouched for beyond it: whatever carries that very tick is in. */
bool held() { return s_hold && s_lock && past_hold(s_vouched) && (int32_t)(s_now - s_k - s_holdTick) >= 0; }
void resume() { s_hold = false; }
uint32_t boardTick() { return s_lock ? s_now - s_k : 0; }

std::string state() {
    char buf[640];
#ifdef __EMSCRIPTEN__
    const std::string ble = std::string(twin_ble_state()) + ',' + (*twin_ble_peer() ? twin_ble_peer() : "-");
    const unsigned long imu = twin_imu_sent();
#else
    const std::string ble = "-,-";
    const unsigned long imu = 0;
#endif
    twin_state::state_line(buf, sizeof buf, lv_tick_get() - s_k, crosspad_app_container(), nav_group(), ble.c_str(), imu);
    return buf;
}

std::string stats() {
    char buf[1400];
    snprintf(buf, sizeof buf,
             "{\"lock\":%d,\"now\":%u,\"k\":%u,\"frames\":%u,\"touch\":%u,\"enc\":%u,\"pad\":%u,\"power\":%u,\"host\":%u,"
             "\"clock\":%u,\"lost\":%u,\"lateMax\":%u,\"checks\":%u,\"same\":%u,\"late\":%u,"
             "\"dApp\":%u,\"dCfg\":%u,\"dHash\":%u,\"dFocus\":%u,\"dScroll\":%u,\"dGeo\":%u,\"dOvl\":%u,"
             "\"spins\":%u,\"fixApp\":%u,\"fixCfg\":%u,\"fixReopen\":%u,\"fixFocus\":%u,\"fixScroll\":%u,\"fixPlace\":%u,\"gaveUp\":%u,"
             "\"feeds\":%u,\"feedsLost\":%u}",
             s_lock ? 1 : 0, (unsigned)s_now, (unsigned)s_k, s_st.frames, s_st.touch, s_st.enc, s_st.pad, s_st.power, s_st.host,
             s_st.clock, s_st.lost, s_st.lateMax, s_st.checks, s_st.same, s_st.late,
             s_st.dApp, s_st.dCfg, s_st.dHash, s_st.dFocus, s_st.dScroll, s_st.dGeo, s_st.dOvl,
             s_spins, s_st.fixApp, s_st.fixCfg, s_st.fixReopen, s_st.fixFocus, s_st.fixScroll, s_st.fixPlace, s_st.gaveUp,
             s_st.feeds, s_st.feedsLost);
    return buf;
}

bool boardTime(time_t* out) {
    if (!s_epochKnown) return false;
    *out = s_epoch + (time_t)((int32_t)(s_now - s_epochTick) / 1000);
    return true;
}
bool heap(uint8_t* ramPct, uint8_t* psramPct) {
    if (!s_heapKnown) return false;
    *ramPct = s_ramPct; *psramPct = s_psramPct;
    return true;
}
bool audioRoute(crosspad_gui::AudioRouteState* out) {
    if (!s_arKnown) return false;
    *out = s_ar;
    return true;
}
bool stmConfig() { return s_stmConfig; }
bool realBoard() { return s_realBoard; }
void setRealBoard(bool real) { s_realBoard = real; }

} // namespace twin
