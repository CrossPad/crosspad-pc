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

/// The control port's runtime_apps: each app, its error and its last lines.
/// Read only: whoever can reach the port must not get to install a program.
std::string statusJson();

/// ProcessApp.cpp: fills the entry's screen and pad logic.
bool loadProcessApp(const InstalledApp& app, crosspad::AppEntry& entry, std::string& error);
/// NativeApp.cpp: loads the library; false and why when it does not fit.
bool loadNativeApp(const InstalledApp& app, crosspad::AppEntry& entry, std::string& error);

} // namespace pc_apps
