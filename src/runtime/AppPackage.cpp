/**
 * @file AppPackage.cpp
 * @brief See AppPackage.hpp.
 */
#include "runtime/AppPackage.hpp"

#include "pc_stubs/pc_platform.h"
#include "runtime/Coprocess.hpp"

#include <ArduinoJson.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace pc_apps {

namespace {

bool validId(const std::string& id)
{
    return !id.empty() && id.size() <= 32 &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") == std::string::npos;
}

/// A file of the app: named inside its folder, and there.
bool fileIn(const fs::path& dir, const std::string& name)
{
    const fs::path p = fs::path(name).lexically_normal();
    std::error_code ec;
    return !name.empty() && p.is_relative() && *p.begin() != ".." && fs::is_regular_file(dir / p, ec);
}

uint64_t stampOf(const fs::path& file)
{
    std::error_code ec;
    const auto t = fs::last_write_time(file, ec);
    return ec ? 0 : static_cast<uint64_t>(t.time_since_epoch().count());
}

/// The system's own tar, where it reads zips (bsdtar); empty where there is none.
/// Named in full: a search would take a tar.exe lying beside the download.
fs::path systemTar()
{
#if defined(_WIN32)
    wchar_t dir[MAX_PATH];
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    const fs::path tar = n && n < MAX_PATH ? fs::path(dir) / "tar.exe" : fs::path();
#elif defined(__APPLE__)
    const fs::path tar = "/usr/bin/tar";
#else
    const fs::path tar;     // GNU tar reads no zips
#endif
    std::error_code ec;
    return fs::exists(tar, ec) ? tar : fs::path();
}

/// What is in the archive is a stranger's: the unpacker runs outside the folder
/// it fills, and Python isolated, so that neither takes a module or a program
/// from the archive. Neither writes outside @p to (no tar -P).
bool unzip(const fs::path& zip, const fs::path& to)
{
    const std::string from = fs::absolute(zip).string(), into = fs::absolute(to).string();
    const fs::path profile = fs::absolute(pc_platform_resolve_profile_dir());
    // Windows' tar reads its arguments in the old code page, which has no "Ł":
    // it gets ASCII names from the folder it runs in, a copy of the archive too.
    const fs::path copy = fs::path(to).concat(".zip");
    std::vector<std::vector<std::string>> unpackers;
    if (const fs::path tar = systemTar(); !tar.empty()) {
        fs::copy_file(from, copy, fs::copy_options::overwrite_existing);
        unpackers.push_back({tar.string(), "-xf", fs::relative(copy, profile).string(), "-C",
                             fs::relative(to, profile).string()});
    }
    for (auto cmd : pythonCommands()) {
        for (const char* a : {"-I", "-m", "zipfile", "-e"}) cmd.emplace_back(a);
        cmd.push_back(from);
        cmd.push_back(into);
        unpackers.push_back(std::move(cmd));
    }
    bool done = false;
    for (const auto& cmd : unpackers) {
        fs::remove_all(to);             // what a failed one left
        fs::create_directories(to);
        auto child = Coprocess::start(cmd, profile.string(), {});
        if (!child) continue;
        child->closeInput();
        char out[512];
        while (child->read(out, sizeof out)) {}
        if ((done = child->wait() == 0)) break;
    }
    fs::remove(copy);
    return done;
}

/// Where the manifest is: @p dir, or the one folder in it (a zip of a folder).
fs::path rootOf(const fs::path& dir)
{
    std::error_code ec;
    if (fs::exists(dir / "manifest.json", ec)) return dir;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (fs::exists(e.path() / "manifest.json", ec)) return e.path();
    return dir;
}

} // namespace

fs::path appsDir() { return fs::path(pc_platform_resolve_profile_dir()) / "apps"; }

std::vector<std::vector<std::string>> pythonCommands()
{
    if (const char* own = std::getenv("CROSSPAD_PYTHON")) return {{own}};
#if defined(_WIN32)
    return {{"py"}, {"python"}};
#elif defined(__APPLE__)
    // A program started from the Finder has a short PATH, and /usr/bin/python3
    // asks for the developer tools when they are not installed.
    return {{"/opt/homebrew/bin/python3"}, {"/usr/local/bin/python3"}, {"python3"}};
#else
    return {{"python3"}};
#endif
}

bool readManifest(const fs::path& dir, Manifest& m, std::string& error)
{
    std::ifstream f(dir / "manifest.json", std::ios::binary);
    JsonDocument doc;
    if (!f) error = "no manifest.json";
    else if (deserializeJson(doc, f) || !doc.is<JsonObject>()) error = "manifest.json is not a JSON object";
    if (!error.empty()) return false;

    m.id = doc["id"] | "";
    m.name = doc["name"] | "";
    m.entry = doc["entry"] | "";
    m.icon = doc["icon"] | "";
    m.version = doc["version"] | "";
    m.recolorIcon = doc["recolor_icon"] | false;
    m.priority = doc["priority"] | 0;
    const std::string type = doc["type"] | "process";
    m.native = type == "native";

    if (!validId(m.id)) error = "\"id\" is 1-32 of a-z 0-9 - _";
    else if (m.name.empty() || m.name.size() > 32) error = "\"name\" is 1-32 bytes";
    else if (!m.native && type != "process") error = "\"type\" is \"process\" or \"native\"";
    else if (!fileIn(dir, m.entry)) error = "\"entry\" is no file of the app: " + m.entry;
    else if (!m.icon.empty() && !fileIn(dir, m.icon)) error = "\"icon\" is no file of the app: " + m.icon;
    return error.empty();
}

std::vector<Package> listPackages()
{
    std::vector<Package> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(appsDir(), ec)) {
        const std::string name = e.path().filename().string();
        if (name[0] == '.' || !e.is_directory(ec)) continue;
        Package p;
        p.dir = e.path();
        if (readManifest(p.dir, p.manifest, p.error) && p.manifest.id != name)
            p.error = "its id is " + p.manifest.id + ", the folder has to be named so";
        p.manifest.id = name;
        p.stamp = stampOf(p.dir / "manifest.json") * 31 + stampOf(p.dir / p.manifest.entry);
        out.push_back(std::move(p));
    }
    std::sort(out.begin(), out.end(),
              [](const Package& a, const Package& b) { return a.manifest.id < b.manifest.id; });
    return out;
}

/// Takes the app out in one step, or not at all: Windows refuses while the
/// app is open, its process being in the folder.
static void takeOut(const std::string& id)
{
    const fs::path old = appsDir() / ".old";
    fs::remove_all(old);
    if (fs::exists(fs::symlink_status(appsDir() / id))) fs::rename(appsDir() / id, old);
    fs::remove_all(old);
}

std::string installPackage(const fs::path& from, std::string& error)
{
    // Put together beside the apps, under a name no scan looks at, and moved
    // into place whole: a running CrossPad never sees half an app.
    const fs::path staging = appsDir() / ".install";
    Manifest m;
    try {
        fs::remove_all(staging);
        fs::create_directories(staging);
        fs::permissions(appsDir(), fs::perms::owner_all);      // what is in it runs as the owner
        if (from.root_name().string().size() > 2) {
            error = "not from the network: " + from.string();      // a Windows share (UNC)
        } else if (fs::is_directory(from)) {
            fs::copy(from, staging, fs::copy_options::recursive);
        } else if (!fs::is_regular_file(from)) {
            error = "no such folder or .zip: " + from.string();
        } else if (!unzip(from, staging)) {
            error = "cannot unpack " + from.string() + " (it takes Python 3, or unpack it and install the folder)";
        }
        const fs::path root = error.empty() ? rootOf(staging) : staging;
        if (error.empty() && readManifest(root, m, error)) {
            // A .zip does not keep it.
            fs::permissions(root / m.entry, fs::perms::owner_exec, fs::perm_options::add);
            takeOut(m.id);
            fs::rename(root, appsDir() / m.id);
        }
    } catch (const fs::filesystem_error& e) {
        error = e.what();
    }
    std::error_code ec;
    fs::remove_all(staging, ec);
    return error.empty() ? m.id : "";
}

bool removePackage(const std::string& id, std::string& error)
{
    std::error_code ec;
    if (!validId(id) || !fs::is_directory(appsDir() / id, ec)) {
        error = "no app is installed as " + id;
    } else try {
        takeOut(id);
    } catch (const fs::filesystem_error& e) {
        error = e.what();
    }
    return error.empty();
}

int runCommandLine(int argc, char** argv)
{
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : "";
        std::string error;
        if (arg == "--install-app") {
            const std::string id = installPackage(value, error);
            if (error.empty()) printf("%s is installed in %s\n", id.c_str(), (appsDir() / id).string().c_str());
        } else if (arg == "--remove-app") {
            if (removePackage(value, error)) printf("%s is removed\n", value);
        } else if (arg == "--list-apps") {
            for (const Package& p : listPackages())
                printf("%-20s %-8s %-24s %s\n", p.manifest.id.c_str(), p.manifest.native ? "native" : "process",
                       p.manifest.name.c_str(), p.error.empty() ? p.manifest.version.c_str() : p.error.c_str());
        } else {
            continue;
        }
        if (!error.empty()) fprintf(stderr, "%s\n", error.c_str());
        return error.empty() ? 0 : 1;
    }
    return -1;
}

} // namespace pc_apps
