// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file JsonText.hpp
 * @brief The control port's JSON writers -- no dependency, one copy for the
 *        server (RemoteControl.cpp) and the verb renderers (ControlJson.cpp).
 */

#include <cstdio>
#include <string>

namespace remote::json {

/// A JSON string: labels carry quotes and line ends.
inline std::string json_quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) {
            out += c;
            continue;
        }
        char esc[8];
        snprintf(esc, sizeof esc, "\\u%04x", c);
        out += esc;
    }
    out += "\"";
    return out;
}

inline std::string json_string(const std::string& key, const std::string& val) {
    return "\"" + key + "\":" + json_quote(val);
}

inline std::string json_bool(const std::string& key, bool val) {
    return "\"" + key + "\":" + (val ? "true" : "false");
}

inline std::string json_int(const std::string& key, long long val) {
    return "\"" + key + "\":" + std::to_string(val);
}

inline std::string json_float(const std::string& key, float val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%g", (double)val);
    return "\"" + key + "\":" + buf;
}

} // namespace remote::json
