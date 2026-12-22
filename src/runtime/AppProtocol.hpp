/**
 * @file AppProtocol.hpp
 * @brief What a process app and CrossPad say to each other: one JSON object
 *        per line, "t" its type. docs/runtime-apps.md lists the messages.
 */
#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pc_apps {

/// A rectangle of RGB565 pixels.
struct Picture {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<uint16_t> pixels;
};

/// A line an app printed.
struct Message {
    std::string type;    ///< "ui", "set", "leds", "note", "canvas"; empty: a line for the log
    std::string log;     ///< that line, its start when it is a long one
    JsonDocument doc;    ///< the message; a canvas's pixels are taken out of it
    Picture picture;     ///< canvas
};

/// Anything that is not a message is a line for the log, so an app may print
/// what it likes; a message that cannot be used says there why.
Message parseLine(const std::string& line);

/// Draws @p p, given in a picture of cw x ch pixels, into @p dst, which shows
/// that picture in dw x dh of them (the nearest one when the sizes differ).
/// The parts outside are cut; returns the rectangle of @p dst that changed.
Picture blit(uint16_t* dst, int stride, int dw, int dh, const Picture& p, int cw, int ch);

} // namespace pc_apps
