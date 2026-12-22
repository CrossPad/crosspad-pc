/**
 * @file AppPackage.hpp
 * @brief The apps installed in this profile: <profile>/apps/<id>/ with a
 *        manifest.json. Files only -- RuntimeApps.hpp runs them.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace pc_apps {

struct Manifest {
    std::string id;             ///< 1-32 of a-z 0-9 - _, the directory's name
    std::string name;           ///< in the launcher
    bool native = false;        ///< "type": a library in this process, else a process of its own
    std::string entry;          ///< the library or the program, a file in the directory
    std::string icon;           ///< a PNG in the directory, or empty
    bool recolorIcon = false;
    int priority = 0;
    std::string version;
};

/// One directory of the apps folder; @p error says why it is no app.
struct Package {
    Manifest manifest;          ///< its id is set in any case
    std::filesystem::path dir;
    std::string error;
    uint64_t stamp = 0;          ///< changes with the manifest and the entry
};

std::filesystem::path appsDir();

/// The manifest in @p dir, checked; false and @p error when it is not one.
bool readManifest(const std::filesystem::path& dir, Manifest& m, std::string& error);

/// Every app folder, by id.
std::vector<Package> listPackages();

/// Copies the app in @p from, a folder or a .zip of one, into the apps folder,
/// in place of one with the same id. Its id, or empty and @p error.
std::string installPackage(const std::filesystem::path& from, std::string& error);
bool removePackage(const std::string& id, std::string& error);

/// The commands that may start Python 3, best first.
std::vector<std::vector<std::string>> pythonCommands();

/// --install-app <folder|zip>, --remove-app <id>, --list-apps: does it and
/// returns the exit status; -1 when @p argv holds none of them.
int runCommandLine(int argc, char** argv);

} // namespace pc_apps
