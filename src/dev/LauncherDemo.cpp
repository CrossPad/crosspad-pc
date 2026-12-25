/**
 * @file LauncherDemo.cpp
 * @brief See LauncherDemo.hpp.
 */
#include "LauncherDemo.hpp"

#include "crosspad_app.hpp"
#include "fw/PcFirmware.hpp"

#include "crosspad-gui/components/ui_toast.h"
#include "crosspad-gui/launcher/launcher_home.h"
#include "crosspad-gui/platform/GuiServices.h"
#include "crosspad/net/WifiTypes.hpp"
#include "crosspad/status/CrosspadStatus.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

using namespace crosspad_gui;

namespace launcher_demo {

namespace {

constexpr uint32_t kCheckMs = 3000;     // the made-up check for new versions
constexpr uint32_t kStartMs = 2000;     // "it runs" before the home is back

struct Kit {
    const char* id;
    const char* name;
    const char* version;
};
/// The first two are in the slots. "nopic" has no icon anywhere.
constexpr Kit kKits[] = {
    {"full", "CrossPad Studio", "1.2.2"}, {"reps", "REPS", "0.2.0"},        {"acid", "ACID", "0.4.1"},
    {"grain", "GRAIN", "0.2.1"},          {"doom", "DOOM", "1.0.3"},        {"pong", "Pong", "1.1.0"},
    {"fxpad", "FX Pad", "0.3.2"},         {"drift", "Drift", "0.3.0"},      {"sdr", "SDR", "0.1.4"},
    {"minimal", "Minimal", "1.2.2"},      {"nopic", "Quiet Rooms", "0.1.0"},
    {"pianotiles", "Granular Texture Workstation", "10.12.3-rc1"},
};

struct Demo {
    bool active = false;
    size_t count = 12;
    LauncherView view = kLauncherViewDefault;
    LauncherBegin begin;
    LauncherCause cause = LauncherCause::Crashed;
    std::string updates;                 // the word, "" = a check that finds one
    bool look = true;                    // Setup's own row
    std::vector<LauncherFw> fw;
    LauncherModel model;
    std::string toDo;                    // the firmware whose options are open
};
Demo d;

template <size_t N>
void put(char (&to)[N], const char* text) { snprintf(to, N, "%s", text); }

void say(const std::string& what) {
    printf("[launcher] %s\n", what.c_str());
    fflush(stdout);
    ui_toast_show(what.c_str(), kStartMs);
}

void makeFirmwares() {
    d.fw.assign(d.count, LauncherFw{});
    for (size_t i = 0; i < d.count; ++i) {
        LauncherFw& f = d.fw[i];
        const Kit& kit = kKits[i % std::size(kKits)];
        const std::string pkg = std::string(kit.id) + "-" + kit.version;
        put(f.version, kit.version);
        if (i < std::size(kKits)) {
            put(f.id, kit.id);
            put(f.name, kit.name);
        } else {   // community ones, with the icons there are
            snprintf(f.id, sizeof f.id, "user%u", static_cast<unsigned>(i));
            if (i % 9 == 5) snprintf(f.name, sizeof f.name, "Somebody's very long idea %u", static_cast<unsigned>(i));
            else snprintf(f.name, sizeof f.name, "Community %u", static_cast<unsigned>(i));
        }
        if (!pc_fw::readPackageIcon(pkg).empty()) put(f.pkg, pkg.c_str());   // else the kit's, or its letter
        f.ready = i < 2;
        f.lastUsed = i == 0;
    }
    launcherAssignPads(d.fw.data(), d.fw.size());
    d.model.fw = d.fw.data();
    d.model.count = d.fw.size();
}

void setUpdates(const std::string& word) {
    d.model.updates = word == "off" ? LauncherUpdates::Off
                    : word == "checking" ? LauncherUpdates::Checking
                    : word == "no-wifi" ? LauncherUpdates::NoWifi : LauncherUpdates::Done;
    if ((word == "update" || word == "updates") && d.count > 0) put(d.fw[0].newVersion, "1.3.0");
    if (word == "updates") {
        if (d.count > 1) put(d.fw[1].newVersion, "0.2.3");
        d.model.launcherNewVersion = "1.1.0";
    }
}

void start(const LauncherFw& fw, const char* how) {
    say(std::string(how) + " " + fw.id);
    lv_timer_t* back = lv_timer_create([](lv_timer_t*) { launcher_home_resume(); }, kStartMs, nullptr);
    lv_timer_set_repeat_count(back, 1);
}

void startFromOptions(void*) {
    const std::string id = d.toDo;
    launcher_page_close();
    for (const LauncherFw& f : d.fw)
        if (id == f.id) say("start " + id);
}

void openOptions(const LauncherFw& fw, void*) {
    printf("[launcher] options %s\n", fw.id);
    fflush(stdout);
    d.toDo = fw.id;
    std::vector<LauncherRow> rows;
    const std::string update = std::string("Update to ") + fw.newVersion, start = std::string("Start ") + fw.version;
    const std::string pad = fw.pad ? std::to_string(fw.pad) : "none";
    if (fw.newVersion[0]) rows.push_back({update.c_str(), nullptr, false, [](void*) { say("update " + d.toDo); }});
    rows.push_back({start.c_str(), nullptr, false, startFromOptions});
    rows.push_back({"Pad", pad.c_str(), true, [](void*) { say("pad of " + d.toDo); }});
    rows.push_back({"Details and older versions", nullptr, true, [](void*) { say("details " + d.toDo); }});
    if (!fw.ready) rows.push_back({"Remove from card", nullptr, false, [](void*) { say("remove " + d.toDo); }});
    launcher_options_open(fw, rows.data(), rows.size());
}

void openSetup(void*) {
    static const LauncherRow kRows[] = {
        {"Wi-Fi", "Studio-Net", true, [](void*) { say("wifi"); }},
        {"Look for updates", "on", false, [](void*) {
             d.look = !d.look;
             launcher_page_set_value(1, d.look ? "on" : "off");
         }},
        {"Beta versions", "off", false, [](void*) { say("beta"); }},
        {"About", "1.0.0", true, [](void*) { say("about"); }},
    };
    launcher_setup_open(kRows, std::size(kRows));
}

LauncherHooks hooks() {
    LauncherHooks h;
    h.start = [](const LauncherFw& fw, bool byItself, void*) {
        start(fw, byItself ? "start by itself" : "start");
        return true;
    };
    h.options = openOptions;
    h.reinstall = [](const LauncherFw& fw, void*) { say(std::string("reinstall ") + fw.id); };
    h.store = [](void*) { say("store"); };
    h.updates = [](void*) { say("updates"); };
    h.wifi = [](void*) { say("wifi"); };
    h.setup = openSetup;
    h.getView = [](void*) { return d.view; };
    h.setView = [](LauncherView v, void*) {
        d.view = v;
        printf("[launcher] view %u\n", static_cast<unsigned>(v));
        fflush(stdout);
    };
    return h;
}

bool understand(const std::string& word) {
    const auto fails = [](LauncherCause cause) {
        d.begin.how = LauncherOpened::DidNotStart;
        d.cause = cause;
        return true;
    };
    if (!word.empty() && word.find_first_not_of("0123456789") == std::string::npos) {
        d.count = std::strtoul(word.c_str(), nullptr, 10);
        return d.count <= kLauncherFwMax;
    }
    if (word == "pads" || word == "shelf") return d.view = word == "pads" ? LauncherView::Pads : LauncherView::Shelf, true;
    if (word == "from-firmware") return d.begin.how = LauncherOpened::FromFirmware, true;
    if (word == "crashed") return fails(LauncherCause::Crashed);
    if (word == "hung") return fails(LauncherCause::Hung);
    if (word == "low-power") return fails(LauncherCause::LowPower);
    if (word == "damaged") return fails(LauncherCause::Damaged);
    for (const char* u : {"off", "checking", "up-to-date", "no-wifi", "update", "updates"})
        if (word == u) return d.updates = word, true;
    return false;
}

} // namespace

bool parseArgs(int argc, char** argv) {
    static constexpr char kArg[] = "--launcher-home";
    constexpr size_t n = sizeof kArg - 1;
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], kArg, n) != 0 || (argv[i][n] && argv[i][n] != '=')) continue;
        d.active = true;
        crosspad_app_set_lcd_only(true);
        std::stringstream words(argv[i][n] ? argv[i] + n + 1 : "");
        for (std::string word; std::getline(words, word, ',');) {
            if (understand(word)) continue;
            fprintf(stderr, "--launcher-home: '%s' is not one of its words (src/dev/LauncherDemo.hpp)\n", word.c_str());
            return false;
        }
    }
    return true;
}

bool active() { return d.active; }

void open() {
    makeFirmwares();
    crosspad::CrosspadStatus& status = platformStatus();   // the corner's; its bars need Wi-Fi allowed in the profile
    status.wifiState = static_cast<uint8_t>(d.updates == "no-wifi" ? crosspad::WifiLinkState::Failed : crosspad::WifiLinkState::Up);
    status.wifiRssi = -55;
    setUpdates(d.updates.empty() ? "checking" : d.updates);
    launcher_home_open(lv_screen_active(), hooks(), d.begin, d.model);
    if (d.begin.how == LauncherOpened::DidNotStart && d.count > 0) launcher_failed_open(d.fw[0].id, d.cause);
    if (!d.updates.empty()) return;
    lv_timer_t* found = lv_timer_create([](lv_timer_t*) {
        setUpdates("update");
        launcher_home_update(d.model);
    }, kCheckMs, nullptr);
    lv_timer_set_repeat_count(found, 1);
}

} // namespace launcher_demo
