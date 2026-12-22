/**
 * @file DropFiles.cpp
 * @brief Samples off the computer's disk: files and folders dropped on the
 *        window are copied onto the card, under /Dropped.
 *
 * A copy, not a link: a kit that plays them is a kit of the card's, which a
 * CrossPad reads as it is. The browsers (the Sampler's pad editor, the
 * Slicer, the Recorder) find them in /Dropped; the card's /Computer is the
 * computer's home folder, for picking a sample where it lies
 * (pc_platform_set_sdcard_path()).
 */

#include "hal/hal.h"

#include "crosspad-gui/components/ui_toast.h"
#include "pc_stubs/GuiThread.hpp"
#include "pc_stubs/pc_platform.h"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::vector<std::string> s_dropped;   // since SDL_DROPBEGIN; the filter's thread only

/// What the browsers list as audio (FILTER_AUDIO).
bool is_audio(const fs::path& p)
{
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return ext == ".wav" || ext == ".mp3";
}

/// @p from's audio files into @p to, folders kept; how many.
int copy_audio(const fs::path& from, const fs::path& to)
{
    std::error_code ec;
    if (!fs::is_directory(from, ec)) {
        if (!is_audio(from)) return 0;
        fs::create_directories(to, ec);
        return fs::copy_file(from, to / from.filename(), fs::copy_options::overwrite_existing, ec) ? 1 : 0;
    }
    int n = 0;
    const fs::path into = to / from.filename();
    for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || !is_audio(it->path())) continue;
        const fs::path dst = into / fs::relative(it->path(), from, ec);
        fs::create_directories(dst.parent_path(), ec);
        if (fs::copy_file(it->path(), dst, fs::copy_options::overwrite_existing, ec)) ++n;
    }
    return n;
}

/// One drop, off the LVGL thread: a folder of samples can take a while.
void copy_dropped(std::vector<std::string> paths)
{
    const std::string card = pc_platform_get_sdcard_path();
    if (card.empty()) {
        pc_gui::post([] { ui_toast_show("No SD card: insert one first (the card slot)", 4000, UI_TOAST_WARNING); });
        return;
    }
    pc_gui::background([card, paths = std::move(paths)] {
        int n = 0;
        for (const std::string& p : paths) n += copy_audio(fs::u8path(p), fs::u8path(card) / "Dropped");
        printf("[Drop] %d audio file(s) copied to %s/Dropped\n", n, card.c_str());
        pc_gui::post([n] {
            char msg[96];
            if (n) std::snprintf(msg, sizeof(msg), "%d sample%s on the card: /Dropped", n, n == 1 ? "" : "s");
            else   std::snprintf(msg, sizeof(msg), "Nothing to copy: WAV or MP3 only");
            ui_toast_show(msg, 4000, n ? UI_TOAST_SUCCESS : UI_TOAST_WARNING);
        });
    });
}

} // namespace

int sdl_drop_filter(SDL_Event* e)
{
    switch (e->type) {
    case SDL_DROPBEGIN:
        s_dropped.clear();
        break;
    case SDL_DROPFILE:
        if (e->drop.file) s_dropped.emplace_back(e->drop.file);
        break;
    case SDL_DROPCOMPLETE:
        if (!s_dropped.empty()) copy_dropped(std::move(s_dropped));
        s_dropped.clear();
        break;
    default:
        return 1;
    }
    /* Taken here, so freed here: nothing after the filter reads drops. */
    SDL_free(e->drop.file);
    return 0;
}
