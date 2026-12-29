#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>

/// The card's paths where they meet the computer's (pc_stubs/PcPlatformStubs.cpp).
namespace card_path {

inline std::string home_link(const std::string& root) { return root + "/Computer"; }

/// The home folder as /Computer in the card's root, made once.
inline void link_home(const std::string& root)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const char* home = std::getenv("HOME");
    const fs::path link = fs::u8path(home_link(root));
    if (home && *home && !fs::exists(fs::symlink_status(link, ec)))
        fs::create_directory_symlink(home, link, ec);
}

/// ... and taken away: the link alone, never what it points at, nor a folder
/// of that name.
inline void unlink_home(const std::string& root)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path link = fs::u8path(home_link(root));
    if (fs::is_symlink(fs::symlink_status(link, ec))) fs::remove(link, ec);
}

/// Whether @p path is @p root or in it once every link and ".." is followed.
/// It need not exist.
inline bool inside(const std::string& root, const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path r = fs::weakly_canonical(fs::u8path(root + "/."), ec);
    if (ec) return false;
    const fs::path p = fs::weakly_canonical(fs::u8path(path), ec);
    if (ec) return false;
    auto end = r.end();
    if (r.has_relative_path() && !r.has_filename()) --end;     // "/card/" has an empty last part
    return std::mismatch(r.begin(), end, p.begin(), p.end()).first == end;
}

/// Where @p path of a followed CrossPad's card is, or of the assets. "" for
/// one that is in neither: it came over a port, and names nothing else of the
/// computer's.
inline std::string followed(const std::string& root, const std::string& assets, const std::string& path)
{
    auto starts = [&](const std::string& with) { return !with.empty() && path.compare(0, with.size(), with) == 0; };
    if (starts(assets)) return inside(assets, path) ? path : std::string();
    if (root.empty() || path.empty()) return {};
    const std::string file = starts(root) ? path : root + (path[0] == '/' ? "" : "/") + path;
    return inside(root, file) ? file : std::string();
}

}  // namespace card_path
