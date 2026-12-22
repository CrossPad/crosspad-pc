/**
 * @file RuntimeApps.hpp
 * @brief The installed apps (AppPackage.hpp) in the launcher, while CrossPad
 *        runs: they come and go with their folders. LVGL thread.
 */
#pragma once

#include "crosspad/app/AppEntry.hpp"
#include "runtime/AppPackage.hpp"

#include <deque>
#include <string>

namespace pc_apps {

/// An app the launcher has, or had: never freed, since the launcher and the
/// registry keep its strings by pointer.
struct InstalledApp {
    Package package;
    std::string icon;               ///< its path for LVGL
    bool registered = false;
    bool gone = false;              ///< its folder has gone, or holds another version
    std::deque<std::string> log;    ///< the last lines it printed

    void print(const std::string& line);
};

/// Registers what is installed and watches the folder. Once, after the
/// built-in apps are registered and before the launcher is built.
void start();

/// The app registered under this launcher name, or nullptr.
InstalledApp* findInstalled(const char* name);

/// The control port's verbs: runtime_apps, app_install {path}, app_remove
/// {id}. The last two go back to the launcher, which is built again.
std::string control(const std::string& request);

/// ProcessApp.cpp: fills the entry's screen and pad logic.
bool loadProcessApp(const InstalledApp& app, crosspad::AppEntry& entry, std::string& error);
/// Waits until the process of the app closed last is gone, and sees to it.
void endClosedProcess();
/// NativeApp.cpp: loads the library; false and why when it does not fit.
bool loadNativeApp(const InstalledApp& app, crosspad::AppEntry& entry, std::string& error);

} // namespace pc_apps
