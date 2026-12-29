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

#include "DropCopy.hpp"
#include "hal/hal.h"

#include "crosspad-gui/components/ui_toast.h"
#include "crosspad/live/ReadOnly.hpp"
#include "pc_stubs/GuiThread.hpp"
#include "pc_stubs/pc_platform.h"

#include <SDL.h>

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::vector<std::string> s_dropped;   // since SDL_DROPBEGIN; the filter's thread only

/// One drop, off the LVGL thread: a folder of samples can take a while.
void copy_dropped(std::vector<std::string> paths)
{
    if (crosspad::live::cardReadOnly()) {   // a view of a CrossPad: the folder is a copy of its card
        pc_gui::post([] { ui_toast_show("This is the CrossPad's card: nothing is copied onto it", 4000, UI_TOAST_WARNING); });
        return;
    }
    const std::string card = pc_platform_get_sdcard_path();
    if (card.empty()) {
        pc_gui::post([] { ui_toast_show("No SD card: insert one first (the card slot)", 4000, UI_TOAST_WARNING); });
        return;
    }
    pc_gui::background([card, paths = std::move(paths)] {
        int n = 0;
        for (const std::string& p : paths) n += drop_copy::copy_audio(fs::u8path(p), fs::u8path(card) / "Dropped");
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
