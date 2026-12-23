/**
 * @file LiveView.cpp
 * @brief See LiveView.hpp.
 */
#include "twin/LiveView.hpp"

#include <algorithm>
#include <cstdio>

#include "crosspad_app.hpp"
#include "stm32_emu/front/FrontGeometry.hpp"
#include "twin/Control.hpp"
#include "twin/Follow.hpp"
#include "twin/LiveCard.hpp"
#include "twin/Lockstep.hpp"
#ifdef USE_AUDIO
#include "audio/sampler/PcSamplerPort.hpp"
#include "crosspad-sampler/logic/kit_load_task.hpp"
#include "sequencer/PcSequencer.hpp"
#include "song/PcSongEnginePort.hpp"
#endif
#include "crosspad/CrosspadCoreVersion.hpp"
#include "crosspad/kit/IKitManager.hpp"
#include "crosspad/live/BoardModel.hpp"
#include "crosspad/live/LiveSockets.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad-gui/CrosspadGuiVersion.hpp"
#include "crosspad-gui/components/vu_meter.h"
#include "crosspad-gui/design/cp_style.h"
#include "crosspad-gui/twin/place.h"

namespace live_view {
namespace {

namespace live = crosspad::live;

/* The replayed finger loads the kit too, a moment before the CrossPad says so:
 * a difference counts once it has lasted, and is acted on now and then. */
constexpr uint32_t kApartMs = 300, kAgainMs = 2000;

State s_state = State::NotConnected;
std::string s_note;

/// The kit with the CrossPad's path. @p nowMs as poll().
bool s_kitHere = true;             // its pads too, not only its name
void followKit(uint32_t now)
{
#ifdef USE_AUDIO
    static uint32_t apartSince = 0, triedAt = 0;
    static bool apart = false, loaded = false;
    static std::string shown;
    const live::Kit kit = live::boardModel().kit();
    if (kit.loading || crosspad_sampler::kit_load_task_is_loading()) { apart = false; return; }
    auto* mgr = crosspad::getPlatformServices().kitManager;
    if (!mgr) return;
    const crosspad::KitInfo* cur = mgr->getCurrentKit();
    if ((cur ? cur->path : std::string()) == kit.path) {
        if (loaded) { loaded = false; twin::reopen(); }    // an app that was there first has the pads of none
        apart = false;
        s_kitHere = kit.path.empty() || crosspad_pc::sampler_port_kit_on_card(kit.path);
        return;
    }
    if (!apart) { apart = true; apartSince = now; }
    if (now - apartSince < kApartMs || (shown == kit.path && now - triedAt < kAgainMs)) return;
    if (!crosspad_pc::sampler_port_follow_kit(kit.path, kit.name)) return;
    printf("[live] the CrossPad's kit: %s\n", kit.path.empty() ? "none" : kit.path.c_str());
    shown = kit.path;
    loaded = true;
    triedAt = now;
#else
    (void)now;
#endif
}

/// The app in front on the CrossPad that is not on this screen, once that has
/// lasted: one this program is built without, or an older one that says no more.
std::string missingApp(uint32_t now)
{
    constexpr uint32_t kMissingMs = 2000;
    static uint32_t since = 0;
    static bool apart = false;
    const auto& b = live::boardModel();
    if (!b.has(live::Section::Place)) return {};
    uint32_t tick = 0;
    const std::string app = b.place(tick).app;
    if (app.empty() || crosspad_gui::Place::here().app == app) { apart = false; return {}; }
    if (!apart) { apart = true; since = now; }
    return now - since >= kMissingMs ? app : std::string();
}

struct Look { const char* name; uint32_t color; };
Look look(State s)
{
    switch (s) {
        case State::Live:             return {"LIVE", 0x18C964};
        case State::CatchingUp:       return {"CATCHING UP", 0xF5A524};
        case State::DifferentVersion: return {"DIFFERENT VERSION", 0xF5A524};
        case State::NotConnected:     break;
    }
    return {"NOT CONNECTED", 0x8A9099};
}

/* ── the strip ─────────────────────────────────────────────────────────── */

constexpr int32_t kStripH = 34;
constexpr uint32_t kText = 0xD7DAE0, kQuiet = 0x7C828C;
lv_obj_t *s_dot, *s_word, *s_who, *s_usb, *s_card, *s_line, *s_dim, *s_keys;

lv_obj_t* text(lv_obj_t* parent, const lv_font_t* font, uint32_t color)
{
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

void paint(const Link& link)
{
    if (!s_dot) return;
    const Look l = look(s_state);
    cp_style_color(s_dot, LV_STYLE_BG_COLOR, lv_color_hex(l.color));
    cp_style_color(s_word, LV_STYLE_TEXT_COLOR, lv_color_hex(l.color));
    cp_label_text(s_word, l.name);
    const live::BoardModel& b = live::boardModel();
    const live::Device d = b.device();
    if (!link.board.empty()) cp_label_text(s_who, link.board.c_str());   // who it was, once it is gone
    static bool cable = false;
    if (cable != link.connected) {
        cable = link.connected;
        crosspad_app_show_usb(cable, "");
    }
    const auto usb = b.live() && link.connected ? (live::UsbProfile)d.usb : live::UsbProfile::Unknown;
    cp_label_text(s_usb, usb == live::UsbProfile::MidiAudio ? "MIDI + Audio" : usb == live::UsbProfile::MidiSerial ? "MIDI + Serial" : "");
    const std::string card = link.connected && link.tellsFiles ? live_card::progress() : "";
    cp_label_text(s_card, card.c_str());
    // No room for both beside a long name.
    if (card.empty() == lv_obj_has_flag(s_keys, LV_OBJ_FLAG_HIDDEN)) lv_obj_set_flag(s_keys, LV_OBJ_FLAG_HIDDEN, !card.empty());
    cp_label_text(s_line, s_note.c_str());
    if (s_note.empty() != lv_obj_has_flag(s_line, LV_OBJ_FLAG_HIDDEN)) lv_obj_set_flag(s_line, LV_OBJ_FLAG_HIDDEN, s_note.empty());
    // The last picture must not pass for a live one.
    const bool dim = s_state == State::NotConnected;
    if (dim == lv_obj_has_flag(s_dim, LV_OBJ_FLAG_HIDDEN)) lv_obj_set_flag(s_dim, LV_OBJ_FLAG_HIDDEN, !dim);
}

} // namespace

void createStrip(lv_obj_t* screen)
{
    namespace g = emu_front;
    s_dim = lv_obj_create(screen);
    lv_obj_remove_style_all(s_dim);
    lv_obj_set_pos(s_dim, 0, 0);
    lv_obj_set_size(s_dim, g::WIN_W, g::WIN_H);
    lv_obj_set_style_bg_color(s_dim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_dim, LV_OPA_50, 0);
    lv_obj_remove_flag(s_dim, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* strip = lv_obj_create(screen);
    lv_obj_remove_style_all(strip);
    lv_obj_set_size(strip, g::WIN_W, kStripH);
    lv_obj_set_style_bg_color(strip, lv_color_hex(0x202226), 0);
    lv_obj_set_style_bg_opa(strip, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(strip, 14, 0);
    lv_obj_set_style_pad_column(strip, 10, 0);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(strip, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));

    s_dot = lv_obj_create(strip);
    lv_obj_remove_style_all(s_dot);
    lv_obj_set_size(s_dot, 10, 10);
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, 0);
    s_word = text(strip, &lv_font_montserrat_14, kText);
    s_who = text(strip, &lv_font_montserrat_14, kText);
    s_usb = text(strip, &lv_font_montserrat_14, kQuiet);
    s_card = text(strip, &lv_font_montserrat_12, kQuiet);
    lv_obj_t* gap = lv_obj_create(strip);
    lv_obj_remove_style_all(gap);
    lv_obj_set_flex_grow(gap, 1);
    s_keys = text(strip, &lv_font_montserrat_12, kQuiet);
    lv_label_set_text(s_keys, "Tab: screen only    Esc: close");
    lv_obj_t* other = lv_obj_create(strip);
    lv_obj_remove_style_all(other);
    lv_obj_set_size(other, LV_SIZE_CONTENT, 22);
    lv_obj_set_style_pad_hor(other, 10, 0);
    lv_obj_set_style_radius(other, 11, 0);
    lv_obj_set_style_border_width(other, 1, 0);
    lv_obj_set_style_border_color(other, lv_color_hex(kQuiet), 0);
    lv_obj_t* name = text(other, &lv_font_montserrat_12, kText);
    lv_label_set_text(name, "Simulator");
    lv_obj_center(name);
    twin_control::setButton(other, twin_view::toSimulator);

    // Under the strip, over the cable: nothing to read there.
    s_line = text(screen, &lv_font_montserrat_14, 0xF5A524);
    lv_obj_set_pos(s_line, 0, kStripH);
    lv_obj_set_width(s_line, g::WIN_W);
    lv_label_set_long_mode(s_line, LV_LABEL_LONG_DOT);
    lv_obj_set_style_bg_color(s_line, lv_color_hex(0x202226), 0);
    lv_obj_set_style_bg_opa(s_line, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_line, 14, 0);
    lv_obj_set_style_pad_bottom(s_line, 8, 0);
}

void poll(uint32_t now, const Link& link)
{
    const live::BoardModel& b = live::boardModel();
    const bool told = b.live();
    if (link.connected && told) {
#ifdef USE_AUDIO
        crosspad_pc::sequencer_follow(now);
        crosspad_pc::song_engine_follow();
#endif
        followKit(now);
        static live::LiveSockets sockets{live::boardModel()};
        sockets.follow(now);
        if (b.has(live::Section::Device)) crosspad_app_set_layout(b.device().topBar, b.apps());
        const live::Meters m = b.meters();
        crosspad_gui::vu_set_levels(m.levelL, m.levelR);
    }

    static uint32_t nextAt = 0;
    if ((int32_t)(now - nextAt) < 0) return;
    nextAt = now + 100;
    s_note.clear();
    if (!link.connected) {
        s_state = State::NotConnected;
    } else if (link.board.empty()) {
        s_state = State::CatchingUp;
    } else if (!link.tellsState) {
        s_state = State::DifferentVersion;
        s_note = "This firmware does not send its transport, kit and lights, and takes no input: update the CrossPad.";
    } else if (!told) {
        s_state = State::CatchingUp;
    } else {
        const live::Device d = b.device();
        s_state = State::Live;
        std::string other;
        if (d.core != CROSSPAD_CORE_VERSION) other = "crosspad-core " + d.core + ", here " CROSSPAD_CORE_VERSION;
        if (d.gui != CROSSPAD_GUI_VERSION)
            other += (other.empty() ? "" : "; ") + ("crosspad-gui " + d.gui + ", here " CROSSPAD_GUI_VERSION);
        if (!link.takesInput) s_note = "This firmware takes no input from the computer: update the CrossPad to control it from here.";
        const std::string missing = missingApp(now);
        if (!missing.empty()) s_note = "The CrossPad has " + missing + " open: this program cannot show it.";
        else if (!other.empty()) s_note = "The CrossPad has " + other;
        if (!other.empty()) s_state = State::DifferentVersion;
#ifdef USE_AUDIO
        if (!s_note.empty())
            ;
        else if (link.tellsFiles && !live_card::syncing().empty())
            s_note = live_card::syncing();
        else if (link.tellsFiles && !live_card::copied())
            ;                                    // it may be on its way
        else if (!link.tellsFiles && crosspad_pc::song_engine_missing())   // else a new one, nothing saved yet
            s_note = "The song \"" + b.song().name + "\" is not in this computer's copy of the card.";
        else if (!s_kitHere)
            s_note = "The kit \"" + b.kit().name + "\" is not in this computer's copy of the card.";
#endif
    }
    if (*twin_control::refusal()) s_note = twin_control::refusal();
    paint(link);
}

State state() { return s_state; }
const char* stateName() { return look(s_state).name; }
std::string note() { return s_note; }

} // namespace live_view
