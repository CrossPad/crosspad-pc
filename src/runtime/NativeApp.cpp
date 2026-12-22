/**
 * @file NativeApp.cpp
 * @brief A native app: a library built with sdk/native against this CrossPad,
 *        whose screen is its own code in this process.
 */
#include "runtime/RuntimeApps.hpp"

#ifndef _WIN32
#include "crosspad_plugin_abi.h"

#include <dlfcn.h>
#include <unistd.h>
#endif

namespace pc_apps {

bool loadNativeApp(const InstalledApp& app, crosspad::AppEntry& entry, std::string& error)
{
#ifdef _WIN32
    (void)app;
    (void)entry;
    error = "native apps run on Linux and macOS only";
    return false;
#else
    // From a copy under a name of its own: the loader takes a library it has
    // under the same path for the same one, and a new build would never load.
    // The library stays loaded, its folder may go.
    static int s_loaded = 0;
    namespace fs = std::filesystem;
    const Package& p = app.package;
    const fs::path copy =
        appsDir() / (".load-" + std::to_string(getpid()) + "-" + std::to_string(s_loaded++) + ".so");
    std::error_code ec;
    fs::copy_file(p.dir / p.manifest.entry, copy, fs::copy_options::overwrite_existing, ec);
    void* lib = ec ? nullptr : dlopen(copy.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        const char* why = ec ? nullptr : dlerror();
        error = why ? why : ec.message();
    }
    fs::remove(copy, ec);
    if (!lib) return false;

    const auto abi = reinterpret_cast<const char* (*)()>(dlsym(lib, "crosspad_plugin_abi"));
    const auto make = reinterpret_cast<void (*)(crosspad::AppEntry*)>(dlsym(lib, "crosspad_plugin_entry"));
    if (!abi || !make) error = "the library has no CROSSPAD_PLUGIN()";
    else if (std::string(abi()) != CROSSPAD_PLUGIN_ABI)
        error = std::string("built for another CrossPad: ") + abi() + ", this one is " CROSSPAD_PLUGIN_ABI;
    else make(&entry);
    if (error.empty() && !entry.createLVGL) error = "the library's entry has no createLVGL";
    if (!error.empty()) dlclose(lib);
    return error.empty();
#endif
}

} // namespace pc_apps
