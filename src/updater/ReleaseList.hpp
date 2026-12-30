#pragma once

/**
 * @file ReleaseList.hpp
 * @brief Which version a GitHub release holds, and which one is the newest
 */

#include <crosspad/fw/Semver.hpp>

#include <ArduinoJson.h>
#include <string>

namespace release_list {

inline bool isVersion(const std::string& text)
{
    crosspad::Semver v;
    return crosspad::Semver::parse(text.c_str(), v);
}

inline bool isPrerelease(const std::string& version)
{
    crosspad::Semver v;
    return crosspad::Semver::parse(version.c_str(), v) && v.pre[0];
}

inline std::string withoutV(const std::string& tag)
{
    return !tag.empty() && (tag[0] == 'v' || tag[0] == 'V') ? tag.substr(1) : tag;
}

/// The tag's version ("v0.3.1"). The release "dev" is replaced in place and
/// keeps its tag: its version is the last word of its name
/// ("CrossPad PC 0.4.0-dev.12", .github/workflows/ci.yml).
inline std::string version(JsonObjectConst release)
{
    const std::string tag = release["tag_name"] | "";
    if (isVersion(tag)) return withoutV(tag);
    const std::string name = release["name"] | "";
    const std::string last = name.substr(name.rfind(' ') + 1);   // npos + 1 = 0: all of it
    return isVersion(last) ? withoutV(last) : withoutV(tag);
}

/// The highest version in a list of releases, whose order says nothing about
/// it; null when the list is empty.
inline JsonObjectConst newest(JsonArrayConst releases)
{
    JsonObjectConst best;
    for (JsonObjectConst release : releases)
        if (best.isNull() || crosspad::compareVersionText(version(release).c_str(), version(best).c_str()) > 0)
            best = release;
    return best;
}

} // namespace release_list
