/**
 * @file JsonFile.hpp
 * @brief A JSON file written beside the old one, then put in its place: a
 *        process killed meanwhile leaves the old file whole.
 */
#pragma once

#include <ArduinoJson.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

inline bool writeJsonFile(const std::string& path, const JsonDocument& doc)
{
    const std::string tmp = path + ".tmp";
    std::error_code ec;
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (f.is_open()) serializeJsonPretty(doc, f);
        if (!f.flush()) ec = std::make_error_code(std::errc::io_error);
    }
    if (!ec) std::filesystem::rename(tmp, path, ec);
    if (ec) printf("[Files] Could not write %s: %s\n", path.c_str(), ec.message().c_str());
    return !ec;
}
