/**
 * @file LauncherDemo.cpp
 * @brief See LauncherDemo.hpp.
 */
#include "LauncherDemo.hpp"

#include "crosspad_app.hpp"
#include "fw/PcFirmware.hpp"

#include "crosspad-gui/components/ui_toast.h"
#include "crosspad-gui/launcher/launcher_download.h"
#include "crosspad-gui/launcher/launcher_home.h"
#include "crosspad-gui/launcher/launcher_net.h"
#include "crosspad-gui/platform/GuiServices.h"
#include "crosspad/net/WifiTypes.hpp"
#include "crosspad/status/CrosspadStatus.hpp"

#include <algorithm>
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
constexpr uint32_t kScanMs = 1500;
constexpr uint32_t kJoinMs = 1500;
constexpr uint32_t kLoadTickMs = 100;
constexpr uint32_t kLoadBytes = 3565158;        // 3.4 MB
constexpr char kOnlyPassword[] = "groove123";   // of every made-up network that has one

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
/// The community's, from the 13th on: with these icons in turn, some without.
constexpr const char* kNames[] = {
    "Aurora", "Basement", "Cassette", "Dust", "Echo Lab", "Foghorn", "Glass", "Harbor", "Ivory", "Jupiter", "Kettle", "Lantern", "Marble",
    "Nightbus", "Orbit", "Paper", "Quartz", "Rust", "Saffron", "Tundra", "Umbra", "Velvet", "Willow", "Xylo", "Yonder", "Zebra",
};
/// The word "names": what people may call theirs, from the third on.
constexpr const char* kOddNames[] = {
    "Quiet Rooms", "\xC5\x81" "\xC3\xB3" "d\xC5\xBA Nights", "\xE6\x9D\xB1\xE4\xBA\xAC", "808 Kit", "Quiet Rooms", "\xC3\x89" "clair",
    "The Long and Winding Name of a Firmware", "acid", "ACID",
};

struct Demo {
    bool active = false;
    size_t count = 12;
    LauncherView view = kLauncherViewDefault;
    LauncherBegin begin;
    LauncherCause cause = LauncherCause::Crashed;
    bool odd = false;
    std::string updates;                 // the word, "" = a check that finds one
    std::vector<LauncherFw> fw;
    LauncherModel model;
    std::string toDo;                    // the firmware whose options are open
    bool wifiOn = true;
    std::vector<LauncherNet> nets;
    std::string joining;
    bool rightPassword = false;
    LauncherUpdateInfo info;
    LauncherDownload load;               // the job's
    std::string loadId;                  // whose, "" = none runs
    lv_timer_t* loading = nullptr;
    int waited = 0;
    bool failedOnce = false;
    std::string loadWord;                // a stage to stand still in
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
            else {
                const size_t k = i - std::size(kKits), round = k / std::size(kNames);
                snprintf(f.name, sizeof f.name, round ? "%s %u" : "%s", kNames[k % std::size(kNames)], static_cast<unsigned>(round + 1));
            }
        }
        if (d.odd && i >= 2 && i - 2 < std::size(kOddNames)) put(f.name, kOddNames[i - 2]);
        if (!pc_fw::readPackageIcon(pkg).empty()) put(f.pkg, pkg.c_str());   // else the kit's, or its letter
        f.ready = i < 2;
        f.lastUsed = i == 0;
        f.recent = i < 3 ? static_cast<uint8_t>(i + 1) : 0;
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

LauncherNet* netCalled(const std::string& ssid) {
    for (LauncherNet& n : d.nets)
        if (ssid == n.ssid) return &n;
    return nullptr;
}

void makeNets(bool connected) {
    static constexpr struct { const char* ssid; LauncherNetState state; bool open; } kNets[] = {
        {"Studio-Net", LauncherNetState::Saved, false},
        {"Rehearsal room", LauncherNetState::New, false},
        {"Phone hotspot", LauncherNetState::New, false},
        {"Cafe", LauncherNetState::New, true},
        {"\xC5\xBB\xC3\xB3\xC5\x82ty S\xC5\x82o\xC5\x84", LauncherNetState::New, false},
        {"A network name of 32 characters.", LauncherNetState::Saved, false},
    };
    d.nets.assign(std::size(kNets), LauncherNet{});
    for (size_t i = 0; i < d.nets.size(); ++i) {
        put(d.nets[i].ssid, kNets[i].ssid);
        d.nets[i].state = kNets[i].state;
        d.nets[i].open = kNets[i].open;
        d.nets[i].kept = kNets[i].state == LauncherNetState::Saved;
    }
    if (connected) d.nets[0].state = LauncherNetState::Connected;
}

/// The networks as they are now, told to the pages and the home.
void netChanged(bool scanning = false) {
    const LauncherNet* up = nullptr;
    for (const LauncherNet& n : d.nets)
        if (n.state == LauncherNetState::Connected) up = &n;
    crosspad::CrosspadStatus& status = platformStatus();   // the corner's; its bars need Wi-Fi allowed in the profile
    status.wifiState = static_cast<uint8_t>(up ? crosspad::WifiLinkState::Up : crosspad::WifiLinkState::Failed);
    status.wifiRssi = -55;
    d.model.network = up ? up->ssid : nullptr;
    if (!up) d.model.updates = LauncherUpdates::NoWifi;
    else if (d.model.updates == LauncherUpdates::NoWifi) d.model.updates = LauncherUpdates::Done;
    d.info.online = up != nullptr;
    LauncherWifi w;
    w.on = d.wifiOn;
    w.scanning = scanning;
    w.nets = d.wifiOn ? d.nets.data() : nullptr;
    w.count = d.wifiOn ? d.nets.size() : 0;
    launcher_wifi_update(w);
    launcher_updates_update(d.info);
    launcher_home_update(d.model);
}

/// Off what is joined or being joined; a password that worked is kept.
void leaveNets() {
    d.joining.clear();
    for (LauncherNet& n : d.nets) {
        if (n.state == LauncherNetState::Connected) n.state = LauncherNetState::Saved;
        if (n.state == LauncherNetState::Connecting) n.state = LauncherNetState::New;
    }
}

void once(uint32_t ms, lv_timer_cb_t then) { lv_timer_set_repeat_count(lv_timer_create(then, ms, nullptr), 1); }

void joinNet(const char* ssid, const char* password, void*) {
    LauncherNet* n = netCalled(ssid);
    if (!n) return;
    const std::string name = n->ssid;
    printf("[launcher] join %s, %s\n", n->ssid, password ? "a new password" : "without asking");   // never the password
    fflush(stdout);
    d.rightPassword = !password || std::strcmp(password, kOnlyPassword) == 0;
    leaveNets();
    d.joining = name;
    n->state = LauncherNetState::Connecting;
    netChanged();
    once(kJoinMs, [](lv_timer_t*) {
        LauncherNet* to = d.joining.empty() ? nullptr : netCalled(d.joining);
        if (!to || to->state != LauncherNetState::Connecting) return;
        to->state = d.rightPassword ? LauncherNetState::Connected : LauncherNetState::WrongPassword;
        to->kept = d.rightPassword;
        d.joining.clear();
        netChanged();
    });
}

void scanNets(void*) {
    printf("[launcher] scan\n");
    fflush(stdout);
    netChanged(true);
    once(kScanMs, [](lv_timer_t*) { netChanged(); });
}

void openWifi(void*) {
    LauncherWifiHooks h;
    h.allow = [](bool on, void*) {
        printf("[launcher] wifi %s\n", on ? "on" : "off");
        fflush(stdout);
        d.wifiOn = on;
        leaveNets();
        if (on) scanNets(nullptr);
        else netChanged();
    };
    h.scan = scanNets;
    h.join = joinNet;
    h.disconnect = [](const char* ssid, void*) {
        printf("[launcher] disconnect %s\n", ssid);
        fflush(stdout);
        leaveNets();
        netChanged();
    };
    h.forget = [](const char* ssid, void*) {
        printf("[launcher] forget %s\n", ssid);
        fflush(stdout);
        LauncherNet* n = netCalled(ssid);
        leaveNets();
        if (n) {
            n->state = LauncherNetState::New;
            n->kept = false;
        }
        netChanged();
    };
    LauncherWifi w;
    w.on = d.wifiOn;
    w.nets = d.wifiOn ? d.nets.data() : nullptr;
    w.count = d.wifiOn ? d.nets.size() : 0;
    launcher_wifi_open(h, w);
}

void logLine(const std::string& what) {
    printf("[launcher] %s\n", what.c_str());
    fflush(stdout);
}

/// The new version is in: it is nobody's news any more.
void loaded() {
    logLine("installed " + d.loadId);
    if (d.loadId == "launcher") d.model.launcherNewVersion = nullptr;
    for (LauncherFw& f : d.fw)
        if (d.loadId == f.id) {
            put(f.version, f.newVersion);
            f.newVersion[0] = '\0';
        }
    launcher_home_update(d.model);
}

void endLoad() {
    if (d.loading) lv_timer_delete(d.loading);
    d.loading = nullptr;
}

/// A made-up job: 0.5 s to connect, 4 s of download, a check, the slot. REPS fails once.
void startLoad(void*) {
    endLoad();
    d.load = {};
    d.waited = 0;
    d.loading = lv_timer_create([](lv_timer_t*) {
        LauncherDownload& l = d.load;
        using Stage = LauncherDownloadStage;
        if (l.stage == Stage::Download && !l.total) {
            if (++d.waited < 5) return;
            d.waited = 0;
            l.total = kLoadBytes;
        } else if (l.stage == Stage::Download && l.percent < 100) {
            l.percent = static_cast<uint8_t>(std::min(100, l.percent + 5));
            l.done = kLoadBytes / 100 * l.percent;
            if (d.loadId == "reps" && !d.failedOnce && l.percent > 40) {
                d.failedOnce = true;
                l.stage = Stage::Failed;
                l.why = "the connection was interrupted";
                endLoad();
            }
        } else if (l.stage == Stage::Download) {
            l.stage = Stage::Check;
            l.percent = 0;
        } else if (l.stage == Stage::Check) {
            if (++d.waited < 10) return;
            d.waited = 0;
            l.stage = Stage::Save;
        } else if (l.percent < 100) {
            l.percent = static_cast<uint8_t>(std::min(100, l.percent + 5));
        } else {
            l.stage = Stage::Done;
            endLoad();
            loaded();
        }
        launcher_download_update(l);
    }, kLoadTickMs, nullptr);
}

void openLoad(const LauncherFw* of) {
    LauncherFw own;
    put(own.id, "launcher");
    put(own.name, "Launcher");
    put(own.version, d.info.launcherVersion);
    put(own.newVersion, d.model.launcherNewVersion ? d.model.launcherNewVersion : "");
    const LauncherFw fw = of ? *of : own;
    logLine(std::string("update ") + fw.id);
    d.loadId = fw.id;
    LauncherDownloadHooks h;
    h.cancel = [](void*) {
        logLine("cancel " + d.loadId);
        endLoad();
        once(500, [](lv_timer_t*) {              // the network lets go of it
            d.load.stage = LauncherDownloadStage::Failed;
            launcher_download_update(d.load);
        });
    };
    h.retry = [](void*) {
        logLine("retry " + d.loadId);
        startLoad(nullptr);
    };
    startLoad(nullptr);
    launcher_download_open(h, fw, d.load);
}

/// The word "download-...": the page as it is at one moment.
void openStill() {
    using Stage = LauncherDownloadStage;
    LauncherDownload l;
    std::string w = d.loadWord;
    const auto noted = w.find("-noted");         // a firmware that keeps the board at power-up
    if (noted != std::string::npos) {
        w.erase(noted);
        l.note = "To return: hold pad 16 at power-on";
    }
    l.stage = w == "checking" ? Stage::Check : w == "saving" ? Stage::Save : w == "done" ? Stage::Done : w == "failed" ? Stage::Failed : Stage::Download;
    l.percent = w == "connecting" ? 0 : w == "saving" ? 62 : 46;
    l.total = w == "connecting" ? 0 : kLoadBytes;
    l.done = kLoadBytes / 100 * l.percent;
    if (w == "failed") l.why = "the connection was interrupted";
    LauncherDownloadHooks h;
    h.cancel = [](void*) { logLine("cancel"); };
    h.retry = [](void*) { logLine("retry"); };
    launcher_download_open(h, d.fw[0], l);
}

void openUpdates(void*) {
    LauncherUpdatesHooks h;
    h.update = [](const LauncherFw* fw, void*) { openLoad(fw); };
    h.check = [](void*) {
        printf("[launcher] check\n");
        fflush(stdout);
        d.model.updates = LauncherUpdates::Checking;
        launcher_home_update(d.model);
        once(kCheckMs, [](lv_timer_t*) {
            if (d.model.updates != LauncherUpdates::Checking) return;
            d.model.updates = LauncherUpdates::Done;
            d.info.checked = "just now";
            launcher_updates_update(d.info);
            launcher_home_update(d.model);
        });
    };
    h.automatic = [](bool on, void*) {
        d.info.automatic = on;
        printf("[launcher] automatic %d\n", on);
        fflush(stdout);
        launcher_updates_update(d.info);
    };
    h.beta = [](bool on, void*) {
        d.info.beta = on;
        printf("[launcher] beta %d\n", on);
        fflush(stdout);
        launcher_updates_update(d.info);
    };
    launcher_updates_open(h, d.info);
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
    if (fw.newVersion[0]) rows.push_back({update.c_str(), "3.4 MB", [](void*) {
        for (const LauncherFw& f : d.fw)
            if (d.toDo == f.id) return openLoad(&f);
    }});
    rows.push_back({start.c_str(), nullptr, startFromOptions});
    rows.push_back({"Pad", pad.c_str(), [](void*) { say("pad of " + d.toDo); }});
    rows.push_back({"Details and older versions", nullptr, [](void*) { say("details " + d.toDo); }});
    if (!fw.ready) rows.push_back({"Remove from card", nullptr, [](void*) { say("remove " + d.toDo); }});
    launcher_options_open(fw, rows.data(), rows.size());
}

void openSetup(void*) {
    const LauncherRow rows[] = {
        {"Wi-Fi", d.model.network ? d.model.network : d.wifiOn ? "Not connected" : "Off", openWifi},
        {"About", "1.0.0", [](void*) { say("about"); }},
    };
    launcher_setup_open(rows, std::size(rows));
}

/// "Get more apps", as the launcher fills it: icons by kit, one without.
void openStore(void*) {
    static constexpr struct {
        const char *id, *name, *version, *sub, *heading;
    } kApps[] = {
        {"acid", "ACID", "1.2.3", "2.9 MB", "From CrossPad"},
        {"drift", "Drift", "1.2.3", "2.8 MB", nullptr},
        {"fxpad", "FX Pad", "1.2.3", "2.7 MB", nullptr},
        {"grain", "GRAIN", "1.2.3", "2.9 MB", nullptr},
        {"pong", "Pong", "1.2.3", "2.6 MB", nullptr},
        {"nopic", "Quiet Rooms", "0.1.0", "Somebody  -  1.9 MB", "From the community"},
        {"sdr", "SDR", "0.1.4", "Somebody else  -  2.7 MB", nullptr},
    };
    LauncherFw icons[std::size(kApps)] = {};
    LauncherRow rows[std::size(kApps)];
    for (size_t i = 0; i < std::size(kApps); ++i) {
        put(icons[i].id, kApps[i].id);
        put(icons[i].version, kApps[i].version);
        for (const Kit& kit : kKits) {   // the pictures are those of the packages on the card
            const std::string pkg = std::string(kit.id) + "-" + kit.version;
            if (std::strcmp(kit.id, kApps[i].id) == 0 && !pc_fw::readPackageIcon(pkg).empty()) put(icons[i].pkg, pkg.c_str());
        }
        rows[i].text = kApps[i].name;
        rows[i].value = kApps[i].version;
        rows[i].sub = kApps[i].sub;
        rows[i].icon = &icons[i];
        rows[i].heading = kApps[i].heading;
        rows[i].hint = "Press: download";
        rows[i].user = const_cast<char*>(kApps[i].id);
        rows[i].pressed = [](void* id) { say(std::string("get ") + static_cast<const char*>(id)); };
    }
    LauncherFw title{};
    put(title.name, "Get more apps");
    launcher_options_open(title, rows, std::size(rows));
}

LauncherHooks hooks() {
    LauncherHooks h;
    h.start = [](const LauncherFw& fw, bool byItself, void*) {
        start(fw, byItself ? "start by itself" : "start");
        return true;
    };
    h.options = openOptions;
    h.reinstall = [](const LauncherFw& fw, void*) { say(std::string("reinstall ") + fw.id); };
    h.store = openStore;
    h.updates = openUpdates;
    h.wifi = openWifi;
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
    if (word == "pads") return d.view = LauncherView::Pads, true;
    if (word == "shelf") return d.view = LauncherView::Shelf, true;
    if (word == "list") return d.view = LauncherView::List, true;
    if (word == "names") return d.odd = true;
    if (word == "from-firmware") return d.begin.how = LauncherOpened::FromFirmware, true;
    if (word == "crashed") return fails(LauncherCause::Crashed);
    if (word == "hung") return fails(LauncherCause::Hung);
    if (word == "low-power") return fails(LauncherCause::LowPower);
    if (word == "damaged") return fails(LauncherCause::Damaged);
    if (word.rfind("download-", 0) == 0) {
        d.loadWord = word.substr(9);
        for (const char* at : {"connecting", "loading", "checking", "saving", "done", "failed", "loading-noted", "done-noted"})
            if (d.loadWord == at) return true;
        return false;
    }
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
    makeNets(d.updates != "no-wifi");
    d.info.checked = "2 min ago";
    d.info.launcherVersion = "1.0.0";
    setUpdates(d.updates.empty() ? "checking" : d.updates);
    netChanged();
    launcher_home_open(lv_screen_active(), hooks(), d.begin, d.model);
    if (d.begin.how == LauncherOpened::DidNotStart && d.count > 0) launcher_failed_open(d.fw[0].id, d.cause);
    if (!d.loadWord.empty() && d.count > 0) {
        openUpdates(nullptr);
        openStill();
    }
    if (!d.updates.empty()) return;
    lv_timer_t* found = lv_timer_create([](lv_timer_t*) {
        setUpdates("update");
        launcher_home_update(d.model);
    }, kCheckMs, nullptr);
    lv_timer_set_repeat_count(found, 1);
}

} // namespace launcher_demo
