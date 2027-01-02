#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

/// The files' side of a drop on the window (DropFiles.cpp).
namespace drop_copy {

/// What the browsers list as audio (FILTER_AUDIO).
inline bool is_audio(const std::filesystem::path& p)
{
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return ext == ".wav" || ext == ".mp3";
}

/// @p from's audio files into @p to, folders kept; how many. Not those that
/// are in @p to already: a folder dropped may hold the card, and the copies
/// would be copied again, one level deeper each time, until the disk is full.
inline int copy_audio(const std::filesystem::path& from, const std::filesystem::path& to)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(from, ec)) {
        if (!is_audio(from)) return 0;
        fs::create_directories(to, ec);
        return fs::copy_file(from, to / from.filename(), fs::copy_options::overwrite_existing, ec) ? 1 : 0;
    }
    if (fs::equivalent(from, to, ec)) return 0;
    int n = 0;
    const fs::path into = to / from.filename();
    for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e;
        if (it->is_directory(e) && fs::equivalent(it->path(), to, e)) { it.disable_recursion_pending(); continue; }
        if (!it->is_regular_file(e) || !is_audio(it->path())) continue;
        // By its name in the folder: relative() would follow a linked file to where it lies, out of @p into.
        const fs::path dst = into / it->path().lexically_relative(from);
        fs::create_directories(dst.parent_path(), e);
        if (fs::copy_file(it->path(), dst, fs::copy_options::overwrite_existing, e)) ++n;
    }
    return n;
}

}  // namespace drop_copy
