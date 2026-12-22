/**
 * @file PcExePath.cpp
 * @brief See PcExePath.hpp.
 */

#include "pc_stubs/PcExePath.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__linux__)
#include <climits>
#include <filesystem>
#include <unistd.h>
#elif defined(__APPLE__)
#include <cstdint>
#include <mach-o/dyld.h>
#endif

std::string pc_exe_path()
{
#if defined(_WIN32)
    wchar_t wide[MAX_PATH];
    const DWORD len = GetModuleFileNameW(nullptr, wide, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    std::string path(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(len), path.data(), n, nullptr, nullptr);
    return path;
#elif defined(__linux__)
    char buf[PATH_MAX];
    const ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf));
    if (len <= 0 || len == static_cast<ssize_t>(sizeof(buf))) return {};
    std::string path(buf, static_cast<size_t>(len));
    // Built anew or updated while this one runs: the kernel marks the old
    // file, and the path is the new one's.
    static const std::string kGone = " (deleted)";
    std::error_code ec;
    if (path.size() > kGone.size() && path.compare(path.size() - kGone.size(), kGone.size(), kGone) == 0
        && !std::filesystem::exists(path, ec)) {
        path.erase(path.size() - kGone.size());
    }
    return path;
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof(buf);
    return _NSGetExecutablePath(buf, &size) == 0 ? std::string(buf) : std::string();
#else
    return {};
#endif
}
