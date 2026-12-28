/**
 * @file web_launcher.cpp
 * @brief See web_launcher.hpp.
 */
#include "web_launcher.hpp"

#include <emscripten.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "board/twin_board.h"
#include "crosspad-gui/components/ui_toast.h"
#include "crosspad-gui/launcher/launcher_home.h"

using namespace crosspad_gui;

EM_JS(char*, page_firmwares, (), { return stringToNewUTF8(Module["firmwares"] || ""); });
EM_JS(int, page_opened_by_firmware, (), { return Module["fromFirmware"] ? 1 : 0; });

namespace web_launcher {

namespace {

constexpr uint32_t kToastMs = 2500;

std::vector<LauncherFw> s_fw;
LauncherModel s_model;
LauncherView s_view = kLauncherViewDefault;
std::string s_options;   // the firmware whose page is open

template <size_t N>
void put(char (&to)[N], const std::string& text) { snprintf(to, N, "%s", text.c_str()); }

void read_firmwares() {
    char* text = page_firmwares();
    std::stringstream lines(text);
    free(text);
    s_fw.clear();
    for (std::string line; s_fw.size() < kLauncherFwMax && std::getline(lines, line);) {
        std::stringstream fields(line);
        std::string id, name, version, last;
        std::getline(fields, id, '\t');
        std::getline(fields, name, '\t');
        std::getline(fields, version, '\t');
        std::getline(fields, last, '\t');
        if (id.empty()) continue;
        LauncherFw fw{};
        put(fw.id, id);
        put(fw.name, name.empty() ? id : name);
        put(fw.version, version);
        fw.ready = true;
        fw.lastUsed = last == "1";
        fw.recent = fw.lastUsed ? 1 : 0;
        s_fw.push_back(fw);
    }
    launcherAssignPads(s_fw.data(), s_fw.size());
    s_model = {};
    s_model.fw = s_fw.data();
    s_model.count = s_fw.size();
}

bool start(const LauncherFw& fw, bool, void*) { return twin_switch_firmware(fw.id); }

void options(const LauncherFw& fw, void*) {
    s_options = fw.id;
    const std::string text = std::string("Start ") + fw.version;
    const LauncherRow rows[] = {{text.c_str(), nullptr, [](void*) {
        launcher_pages_close();
        twin_switch_firmware(s_options.c_str());
    }}};
    launcher_options_open(fw, rows, 1);
}

/// Downloads and the radio are the CrossPad's own.
void on_board_only(void*) { ui_toast_show("On your CrossPad, not in the browser", kToastMs); }

} // namespace

void open(lv_obj_t* parent) {
    read_firmwares();
    LauncherHooks h;
    h.start = start;
    h.options = options;
    h.store = h.updates = h.wifi = on_board_only;
    h.setup = [](void*) { launcher_setup_open(nullptr, 0); };
    h.getView = [](void*) { return s_view; };
    h.setView = [](LauncherView view, void*) { s_view = view; };
    LauncherBegin begin;
    if (page_opened_by_firmware()) begin.how = LauncherOpened::FromFirmware;   // no countdown
    launcher_home_open(parent, h, begin, s_model);
}

} // namespace web_launcher
