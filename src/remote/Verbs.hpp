/**
 * @file Verbs.hpp
 * @brief The control port's commands: a table of names and functions.
 *
 * A new one is a line in the table of the file it belongs to: VerbsUi.cpp (the
 * window, the screen, the controls) or VerbsEngine.cpp (kits, sound,
 * settings). It takes the request, fills in the reply after its "ok", and
 * refuses by throwing Refused.
 */
#pragma once

#include <ArduinoJson.h>

#include "lvgl/lvgl.h"

#include <stdexcept>
#include <string>

namespace remote {

/// The request, a JSON object.
class Args {
public:
    explicit Args(JsonObjectConst json) : json_(json) {}

    /// @p dflt when there is no such number.
    int num(const char* key, int dflt = 0) const
    {
        const JsonVariantConst v = json_[key];
        return v.is<double>() ? static_cast<int>(v.as<double>()) : dflt;
    }
    std::string text(const char* key, const char* dflt = "") const { return json_[key] | dflt; }
    bool        flag(const char* key) const { return json_[key] | false; }

    /// A number that has to be there and in [@p lo, @p hi].
    int need(const char* key, int lo, int hi) const;
    int pad() const { return need("pad", 0, 15); }

    JsonObjectConst json() const { return json_; }

private:
    JsonObjectConst json_;
};

/// The reply: {"ok":true, ...} from what is set here, or @p raw as it is.
struct Reply {
    JsonObject  json;
    std::string raw;

    template <typename K> auto operator[](K&& key) { return json[std::forward<K>(key)]; }
};

struct Refused : std::runtime_error { using std::runtime_error::runtime_error; };

inline int Args::need(const char* key, int lo, int hi) const
{
    const int v = num(key, lo - 1);
    if (v < lo || v > hi)
        throw Refused("invalid " + std::string(key) + " (" + std::to_string(lo) + "-" + std::to_string(hi) + ")");
    return v;
}

struct Verb {
    const char* name;
    void (*run)(const Args&, Reply&);
    /// On the client's thread instead of the LVGL one: it touches nothing of
    /// LVGL, and may block.
    bool beside = false;
};

struct Verbs { const Verb* list; size_t count; };
Verbs uiVerbs();
Verbs engineVerbs();

/// Every pass of the LVGL loop: a picture asked for a later moment (shot_at).
void pollShot();

/// The display the pictures and the clicks are of.
extern lv_display_t* s_disp;

} // namespace remote
