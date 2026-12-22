/**
 * @file RuntimeApps.cpp
 * @brief See RuntimeApps.hpp.
 */
#include "runtime/RuntimeApps.hpp"

#include "crosspad-gui/components/app_orchestrator.h"
#include "crosspad/app/AppRegistry.hpp"
#include "crosspad_app.hpp"

#include <ArduinoJson.h>

#include <cstdio>
#include <cstring>
#include <fstream>

namespace pc_apps {

namespace {

constexpr uint32_t kWatchMs = 1000;
constexpr size_t kLogLines = 50;
constexpr uint32_t kMaxIconSide = 256;      // LVGL decodes it into its own heap

std::deque<InstalledApp> s_apps;

InstalledApp* current(const std::string& id)
{
    for (auto& a : s_apps)
        if (!a.gone && a.package.manifest.id == id) return &a;
    return nullptr;
}

bool usableIcon(const std::filesystem::path& file)
{
    unsigned char h[24] = {};
    std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(h), sizeof h);
    const auto side = [&h](int at) { return uint32_t{h[at]} << 24 | h[at + 1] << 16 | h[at + 2] << 8 | h[at + 3]; };
    return !std::memcmp(h, "\x89PNG", 4) && side(16) <= kMaxIconSide && side(20) <= kMaxIconSide;
}

void add(const Package& p)
{
    s_apps.push_back({p, "", false, false, {}});
    InstalledApp& a = s_apps.back();
    std::string& error = a.package.error;
    auto& registry = crosspad::AppRegistry::getInstance();
    const Manifest& m = a.package.manifest;
    crosspad::AppEntry e{};
    if (error.empty() && registry.findApp(m.name.c_str())) error = "there is an app called " + m.name + " already";
    if (error.empty() && (m.native ? loadNativeApp(a, e, error) : loadProcessApp(a, e, error))) {
        a.icon = LV_SYMBOL_FILE;
        if (!m.icon.empty() && usableIcon(p.dir / m.icon)) a.icon = (p.dir / m.icon).generic_string();
        else if (!m.icon.empty()) a.print("[crosspad] the icon is a PNG of at most 256x256");
        e.name = m.name.c_str();
        e.icon = a.icon.c_str();
        e.recolorIcon = m.recolorIcon || a.icon == LV_SYMBOL_FILE;
        e.priority = m.priority;
        const size_t before = registry.getAppCount();
        registry.registerApp(e);
        a.registered = registry.getAppCount() > before;
        if (!a.registered) error = "the launcher is full";
    }
    a.print(a.registered ? "[crosspad] installed" : "[crosspad] not usable: " + error);
}

/// Makes the registry what the folder holds; true when that changed anything.
bool sync()
{
    const auto packages = listPackages();
    bool changed = false;
    for (auto& a : s_apps) {
        if (a.gone) continue;
        bool same = false;
        for (const auto& p : packages) same = same || (p.dir == a.package.dir && p.stamp == a.package.stamp);
        if (same) continue;
        a.gone = changed = true;
        if (a.registered) crosspad::AppRegistry::getInstance().unregisterApp(a.package.manifest.name.c_str());
    }
    for (auto& a : s_apps)      // what did not fit before may now
        if (changed && !a.registered) a.gone = true;
    for (const auto& p : packages) {
        if (current(p.manifest.id)) continue;
        add(p);
        changed = true;
    }
    return changed;
}

/// The launcher is built again for a change, which would end the app in
/// front: the watch waits until there is none.
void watch(lv_timer_t*)
{
    if (!crosspad_gui::AppOrchestrator::getInstance().getForegroundApp() && sync()) crosspad_app_refresh_apps();
}

} // namespace

void InstalledApp::print(const std::string& line)
{
    printf("[app %s] %s\n", package.manifest.id.c_str(), line.c_str());
    log.push_back(line.substr(0, 400));
    if (log.size() > kLogLines) log.pop_front();
}

void start()
{
    sync();
    lv_timer_create(watch, kWatchMs, nullptr);
}

InstalledApp* findInstalled(const char* name)
{
    for (auto& a : s_apps)
        if (!a.gone && a.registered && a.package.manifest.name == name) return &a;
    return nullptr;
}

std::string control(const std::string& request)
{
    JsonDocument in, out;
    deserializeJson(in, request);
    const std::string cmd = in["cmd"] | "";
    std::string error;
    if (cmd == "runtime_apps") {
        JsonArray list = out["apps"].to<JsonArray>();
        for (const auto& a : s_apps) {
            if (a.gone) continue;
            JsonObject o = list.add<JsonObject>();
            o["id"] = a.package.manifest.id;
            o["name"] = a.package.manifest.name;
            o["type"] = a.package.manifest.native ? "native" : "process";
            o["version"] = a.package.manifest.version;
            o["error"] = a.package.error;
            for (const auto& line : a.log) o["log"].add(line);
        }
    } else {
        crosspad_app_go_home();
        endClosedProcess();
        std::string id = in["id"] | "";
        if (cmd == "app_install") id = installPackage(in["path"] | "", error);
        else removePackage(id, error);
        if (sync()) crosspad_app_refresh_apps();
        if (const InstalledApp* a = error.empty() ? current(id) : nullptr) {
            error = a->package.error;
            out["name"] = a->package.manifest.name;
        }
        out["id"] = id;
    }
    out["ok"] = error.empty();
    if (!error.empty()) out["error"] = error;
    std::string reply;
    serializeJson(out, reply);
    return reply;
}

} // namespace pc_apps
