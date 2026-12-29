#pragma once
/**
 * @file LiveCard.hpp
 * @brief What the CrossPad being followed writes to its card, on the screens.
 *
 * CardMirror brings the files; this says which are wanted first (the kit and
 * the song that are open) and, once they are here, has the kit list, the
 * current kit, the open song and its patterns read anew -- each only when the
 * file says something else than what is here already, as the replayed inputs
 * mostly made it the same.
 */
#include <cstdint>
#include <functional>
#include <string>

namespace twin { class CardMirror; }

namespace live_card {

/// Every pass of the LVGL thread's loop, while the CrossPad's card is followed. @p askDraft asks it for
/// the unsaved edits of its kit.
void poll(uint32_t nowMs, twin::CardMirror& mirror, const std::function<void()>& askDraft);
/// Another card is the SD card here from now on, "" for none.
void mount(const std::string& folder);

/// What is on its way, for a person: of what is open, "" for nothing ("Syncing BOOMBAP 01: 3 of 16") ...
std::string syncing();
/// ... and of the whole card ("card: 812 of 2310 files").
std::string progress();
/// What is open on the CrossPad is here: a file not found is not on its way.
bool copied();

} // namespace live_card
