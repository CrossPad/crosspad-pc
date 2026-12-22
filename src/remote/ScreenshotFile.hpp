/**
 * @file ScreenshotFile.hpp
 * @brief The one place the control port writes a file: any local program can
 *        talk to it, so a path it names is not to be trusted.
 */
#pragma once

#include <filesystem>
#include <regex>
#include <string>

namespace remote {

/// @p file is <name>.png directly in the screenshots folder of the checkout
/// @p exe was built in (<exe dir>/../screenshots). The folder has to be there,
/// and neither it nor the file may be a link to somewhere else.
inline bool screenshotFileAllowed(const std::string& file, const std::string& exe)
{
    namespace fs = std::filesystem;
    static const std::regex kName(R"([A-Za-z0-9_.-]+\.png)");
    if (exe.empty()) return false;
    const fs::path want = fs::u8path(file);
    const fs::path folder = fs::u8path(exe).parent_path().parent_path() / "screenshots";
    std::error_code ec;
    if (!want.is_absolute() || !std::regex_match(want.filename().u8string(), kName)) return false;
    if (fs::symlink_status(folder, ec).type() != fs::file_type::directory) return false;
    if (!fs::equivalent(want.parent_path(), folder, ec) || ec) return false;
    const fs::file_type there = fs::symlink_status(want, ec).type();
    return there == fs::file_type::not_found || there == fs::file_type::regular;
}

} // namespace remote
