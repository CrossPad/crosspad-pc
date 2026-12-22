/**
 * @file AppProtocol.cpp
 * @brief See AppProtocol.hpp.
 */
#include "runtime/AppProtocol.hpp"

#include <algorithm>
#include <cstring>

namespace pc_apps {

namespace {

constexpr int kMaxSide = 8192;
constexpr size_t kMaxLog = 400;

/// @p line for the log; a long one is cut, between two characters.
std::string forLog(const std::string& line)
{
    if (line.size() <= kMaxLog) return line;
    size_t end = kMaxLog;
    while (end && (line[end] & 0xC0) == 0x80) end--;
    return line.substr(0, end) + " ... (" + std::to_string(line.size()) + " bytes)";
}

/// Base64 into @p out, which it has to fill exactly.
bool decodeBase64(const char* in, size_t len, uint8_t* out, size_t size)
{
    static const auto table = [] {
        std::vector<int8_t> t(256, -1);
        const char* abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; i++) t[static_cast<uint8_t>(abc[i])] = static_cast<int8_t>(i);
        return t;
    }();
    while (len && in[len - 1] == '=') len--;
    if (len * 3 / 4 != size) return false;
    uint32_t bits = 0;
    int have = 0;
    for (size_t i = 0; i < len; i++) {
        const int8_t v = table[static_cast<uint8_t>(in[i])];
        if (v < 0) return false;
        bits = bits << 6 | static_cast<uint32_t>(v);
        if ((have += 6) < 8) continue;
        have -= 8;
        *out++ = static_cast<uint8_t>(bits >> have);
    }
    return true;
}

const char* takePicture(Message& m)
{
    Picture& p = m.picture;
    p.x = m.doc["x"] | 0;
    p.y = m.doc["y"] | 0;
    p.w = m.doc["w"] | 0;
    p.h = m.doc["h"] | 0;
    if (p.w <= 0 || p.h <= 0 || p.w > kMaxSide || p.h > kMaxSide) return "canvas: w and h are 1-8192";
    if (std::abs(p.x) > kMaxSide || std::abs(p.y) > kMaxSide) return "canvas: x and y are -8192-8192";
    const JsonString data = m.doc["rgb565"].as<JsonString>();
    p.pixels.resize(static_cast<size_t>(p.w) * static_cast<size_t>(p.h));
    if (!data.c_str() ||
        !decodeBase64(data.c_str(), data.size(), reinterpret_cast<uint8_t*>(p.pixels.data()), p.pixels.size() * 2))
        return "canvas: rgb565 is not the base64 of w * h * 2 bytes";
    m.doc.remove("rgb565");
    return nullptr;
}

} // namespace

Message parseLine(const std::string& line)
{
    Message m;
    m.log = forLog(line);
    if (line.empty() || line[0] != '{' || deserializeJson(m.doc, line) || !m.doc["t"].is<const char*>()) return m;
    m.type = m.doc["t"].as<const char*>();

    std::string why;
    if (m.type == "canvas") {
        if (const char* e = takePicture(m)) why = e;
    } else if (m.type != "ui" && m.type != "set" && m.type != "leds" && m.type != "note") {
        why = "no message is called \"" + forLog(m.type) + "\"";
    }
    m.log = why.empty() ? "" : "[crosspad] " + why;
    if (!why.empty()) m.type.clear();
    return m;
}

Picture blit(uint16_t* dst, int stride, int dw, int dh, const Picture& p, int cw, int ch)
{
    // The first pixel of `to` that shows pixel v of `from`, inside `to`.
    const auto first = [](int v, int from, int to) {
        return static_cast<int>(std::clamp<int64_t>((int64_t{v} * to + from - 1) / from, 0, to));
    };
    Picture changed;
    changed.x = first(p.x, cw, dw);
    changed.y = first(p.y, ch, dh);
    changed.w = first(p.x + p.w, cw, dw) - changed.x;
    changed.h = first(p.y + p.h, ch, dh) - changed.y;
    if (changed.w <= 0 || changed.h <= 0) return {};

    std::vector<int> column(static_cast<size_t>(changed.w));
    for (int i = 0; i < changed.w; i++)
        column[static_cast<size_t>(i)] = static_cast<int>(int64_t{changed.x + i} * cw / dw) - p.x;
    for (int row = changed.y; row < changed.y + changed.h; row++) {
        const uint16_t* src = p.pixels.data() + (int64_t{row} * ch / dh - p.y) * p.w;
        uint16_t* out = dst + int64_t{row} * stride + changed.x;
        if (cw == dw) std::memcpy(out, src + column[0], static_cast<size_t>(changed.w) * 2);
        else for (int c : column) *out++ = src[c];
    }
    return changed;
}

} // namespace pc_apps
