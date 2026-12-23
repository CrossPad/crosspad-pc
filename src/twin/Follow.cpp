/**
 * @file Follow.cpp
 * @brief See Follow.hpp.
 */
#include "twin/Follow.hpp"

#include <SDL.h>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>

#include "DevicePrefs.hpp"
#include "crosspad_app.hpp"
#include "fw/PcFirmware.hpp"
#include "hal/hal.h"
#include "pc_stubs/pc_platform.h"
#include "remote/JsonText.hpp"
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "twin/BoardLink.hpp"
#include "twin/LiveView.hpp"
#include "twin/Lockstep.hpp"
#include "twin/Port.hpp"
#include "crosspad/live/BoardModel.hpp"
#include "crosspad/live/ReadOnly.hpp"
#include "crosspad-gui/components/ui_toast.h"
#include "crosspad-gui/design/cp_scale.h"
#include "crosspad-gui/twin/app_feed.h"

namespace twin_view {

namespace {

constexpr const char* kArg = "--follow";
constexpr const char* kTcp = "tcp:";
constexpr const char* kLookArg = "--look=";       // over the one saved: device, screen
constexpr const char* kLookDevice = "device";
#ifdef _WIN32
constexpr const char* kViewEvent = "Local\\CrossPad.view";
#endif
constexpr double kPortEveryMs = 1000;     // looking for the port, and whether it is still there
constexpr double kSilentMs = 3000;        // a port that says nothing by then has no mirror
constexpr double kRequestMs = 5000;       // from one request of the CrossPad to the next that counts
constexpr double kHelloMs = 3000;         // the name on the picture, after each connection

bool s_active = false;
bool s_noRemote = false;
bool s_device = false;                    // all of the CrossPad, not its screen alone
std::string s_match;

lv_display_t* s_disp = nullptr;
std::unique_ptr<twin::Port> s_port;
twin::BoardLink s_link([](const uint8_t* d, size_t n) { if (s_port) s_port->send(d, n); });
double s_lookAt = -1e9, s_openedAt = 0, s_lockedAt = 0;
bool s_wasLocked = false, s_seen = false, s_busy = false;
std::string s_title, s_name;              // the port's name outlives it

lv_obj_t* s_note = nullptr;               // the words over the picture
std::string s_said;

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void env(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

/* Words over the picture, on a layer the CrossPad's own screens do not use.
 * Built again for every text: the UI scale may have changed. */
void say(const std::string& text) {
    if (text == s_said) return;
    s_said = text;
    if (s_note) lv_obj_delete(s_note);
    s_note = nullptr;
    if (text.empty()) return;
    s_note = lv_label_create(lv_layer_sys());
    lv_label_set_text(s_note, text.c_str());
    lv_obj_set_style_text_font(s_note, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_align(s_note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_note, lv_color_white(), 0);
    lv_obj_set_style_bg_color(s_note, lv_color_hex(0x20242A), 0);
    lv_obj_set_style_bg_opa(s_note, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_note, lv_color_hex(0x8A9099), 0);
    lv_obj_set_style_border_width(s_note, CP_S(1), 0);
    lv_obj_set_style_pad_all(s_note, CP_S(10), 0);
    lv_obj_set_style_radius(s_note, CP_S(8), 0);
    lv_obj_center(s_note);
    if (s_device)                           // on the panel, not on the pads
        lv_obj_align(s_note, LV_ALIGN_TOP_MID, Stm32EmuWindow::LCD_X + Stm32EmuWindow::LCD_W / 2 - Stm32EmuWindow::WIN_W / 2,
                     Stm32EmuWindow::LCD_Y + Stm32EmuWindow::LCD_H / 3);
}

void title(const std::string& t) {
    if (t == s_title) return;
    s_title = t;
    SDL_SetWindowTitle(sdl_hal_window(s_disp), t.c_str());
}

std::string board() { return s_name + (s_link.version().empty() ? "" : " " + s_link.version()); }

void lookForPort(double now) {
    if (now - s_lookAt < kPortEveryMs) return;
    s_lookAt = now;
    if (s_port && !s_port->alive()) s_port.reset();
    if (s_port) return;
    auto receive = [](const uint8_t* d, size_t n) { s_link.onMessage(d, n); };
    s_link.restart();
    s_port = s_match.rfind(kTcp, 0) == 0 ? twin::openTcpPort(s_match.substr(strlen(kTcp)), receive)
                                         : twin::openMidiPort(s_match, receive, s_busy);
    if (!s_port) return;
    s_openedAt = now;
    s_name = s_port->name();
    printf("[follow] connected to %s\n", s_name.c_str());
}

} // namespace

void parseArgs(int argc, char** argv) {
    bool fullscreen = false, plain = false;
    std::string look;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--fullscreen")) fullscreen = true;
        if (!strcmp(argv[i], "--lcd")) plain = true;
        if (!strcmp(argv[i], "--no-remote")) s_noRemote = true;
        if (!strncmp(argv[i], kLookArg, strlen(kLookArg))) look = argv[i] + strlen(kLookArg);
        if (strcmp(argv[i], kArg) != 0) continue;
        s_active = true;
        if (i + 1 < argc && argv[i + 1][0] != '-') s_match = argv[i + 1];
    }
    if (!s_active) return;
    const std::string profile = pc_platform_resolve_profile_dir() + "/follow";
    env("CROSSPAD_PROFILE_DIR", profile);
    crosspad_gui::app_feed::setFollowing(true);
    // The CrossPad writes its card; the copy here is only read.
    crosspad::live::setCardReadOnly(true);
    crosspad::live::boardModel().setClock(twin::boardTick);
    loadDevicePrefs();
    if (devicePrefs().sdcardPath.empty()) {
        std::error_code ec;
        const auto card = std::filesystem::u8path(profile + "/card");
        std::filesystem::create_directories(card, ec);
        if (!ec) setDevicePrefs([&](DevicePreferences& p) { p.sdcardPath = card.u8string(); });
    }
    s_device = !plain && !fullscreen && (look.empty() ? !devicePrefs().followScreenOnly : look == kLookDevice);
    if (!s_device) {
        crosspad_app_set_lcd_only(true);
        if (!plain) crosspad_app_set_hires(true);
        crosspad_app_set_fullscreen(fullscreen);
    }
    env("CROSSPAD_AUDIO", "off");
    env("CROSSPAD_NO_MIDI", "1");
    env("CROSSPAD_NO_SPLASH", "1");
#ifdef _WIN32
    // Kept to the end of the process: needsMidiPort() of the others sees it.
    if (s_match.rfind(kTcp, 0) != 0) CreateEventA(nullptr, TRUE, FALSE, kViewEvent);
#endif
}

bool active() { return s_active; }
bool controlPort() { return !s_active || (!s_noRemote && std::getenv("CROSSPAD_REMOTE_PORT")); }

void attach(lv_display_t* disp) {
    s_disp = disp;
    twin::attach(sdl_hal_get_mouse(), sdl_hal_get_encoder(), /*viewOnly=*/true);
    if (s_device) twin::setOrigin(Stm32EmuWindow::LCD_X, Stm32EmuWindow::LCD_Y);
    sdl_hal_ignore_pointer();
    title("CrossPad live");
}

void poll() {
    if (!s_disp) return;
    const double now = now_ms();
    lookForPort(now);
    if (s_port) s_link.poll(now);
    const bool locked = twin::poll();
    if (locked && !s_wasLocked) s_lockedAt = now;
    s_wasLocked = locked;
    s_seen |= locked;
    live_view::Link link;
    link.connected = locked;
    link.tellsState = s_link.tellsState();
    if (!s_link.version().empty()) link.board = board();
    live_view::poll((uint32_t)now, link);

    if (locked) {
        const bool live = live_view::state() == live_view::State::Live;
        title((live ? "CrossPad live: " : "CrossPad: ") + board());
        // With the device drawn the strip says it, and the picture is left alone.
        say(s_device || now - s_lockedAt >= kHelloMs ? "" : "Showing " + board() + (live_view::note().empty() ? "" : "\n" + live_view::note()));
    } else if (s_port && now - s_openedAt < kSilentMs) {
        say("Connecting to " + s_name);
    } else if (s_port) {
        say(s_name + "\ndoes not answer.\nIt needs firmware v1.1.1 or newer;\nif it has that, start it again.");
        title("CrossPad live: no answer");
    } else if (s_busy) {
        say("Another program holds the CrossPad's\nMIDI port. Close it there.");
        title("CrossPad live: port in use");
    } else {
        say(s_seen ? "The CrossPad is gone.\nThis is its last picture; it goes on\nonce it is connected again."
                   : "No CrossPad here.\nConnect it with USB: the port by the\npower button.");
        title("CrossPad live: not connected");
    }
}

void switchLook() {
    setDevicePrefs([](DevicePreferences& p) { p.followScreenOnly = s_device; });
    saveDevicePrefs();
    const std::string now = std::string(kLookArg) + (s_device ? "device" : "screen");
    const std::string next = std::string(kLookArg) + (s_device ? "screen" : "device");
    // The display is made for one of the two at the start.
    if (crosspad_app_fullscreen()) pc_fw::restartSelf("--fullscreen", next.c_str());
    else                           pc_fw::restartSelf(now.c_str(), next.c_str());
}

void escape() {
    if (crosspad_app_fullscreen()) { crosspad_app_toggle_fullscreen(); return; }
    crosspad_app_quit();
}

void open() {
    if (s_active) return;
    switch (pc_fw::launchSelf({kArg, "--no-remote"})) {
    case pc_fw::Launch::Started: break;
    case pc_fw::Launch::Running: ui_toast_show("The view is open already", 3000); break;
    case pc_fw::Launch::Failed:  ui_toast_show("Could not open the view", 3000, UI_TOAST_ERROR); break;
    }
}

bool needsMidiPort() {
#ifdef _WIN32
    if (HANDLE e = OpenEventA(SYNCHRONIZE, FALSE, kViewEvent)) { CloseHandle(e); return true; }
#endif
    return false;
}

void request(const uint8_t* d, size_t n) {
    static const uint8_t kAsk[] = {0xF0, 0x7D, 0x1F, 0x0B, 0x01, 0xF7};
    static double last = -1e9;
    if (s_active || n != sizeof kAsk || memcmp(d, kAsk, n) != 0 || now_ms() - last < kRequestMs) return;
    last = now_ms();
    if (pc_fw::launchSelf({kArg, "--no-remote"}) == pc_fw::Launch::Started)
        printf("[follow] the CrossPad asked for its view\n");
}

std::string status() {
    using namespace remote::json;
    std::string said = s_said;
    const auto s = crosspad::live::boardModel().stats();
    for (char& c : said) if (c == '\n') c = ' ';
    return "\"port\":" + json_quote(s_port ? s_name : "") + ",\"version\":" + json_quote(s_link.version()) +
           ",\"said\":" + json_quote(said) + ",\"view\":" + json_quote(live_view::stateName()) +
           ",\"note\":" + json_quote(live_view::note()) + ",\"look\":" + json_quote(s_device ? "device" : "screen") +
           ",\"live\":{\"frames\":" + std::to_string(s.frames) + ",\"bad\":" + std::to_string(s.bad) +
           ",\"gaps\":" + std::to_string(s.gaps) + "}";
}

} // namespace twin_view
