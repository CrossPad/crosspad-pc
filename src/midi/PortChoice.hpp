/**
 * @file PortChoice.hpp
 * @brief Which MIDI port to open. Pure string work, so it is tested without a
 *        MIDI system.
 */
#pragma once

#include <cctype>
#include <string>
#include <vector>

namespace midi_devices {

/// One name is part of the other, the case ignored.
inline bool sharesName(std::string a, std::string b)
{
    for (std::string* s : {&a, &b})
        for (char& c : *s) c = (char)std::tolower((unsigned char)c);
    return !a.empty() && !b.empty() && (a.find(b) != std::string::npos || b.find(a) != std::string::npos);
}

/// A port nobody means when they pick none: ALSA's loop back to ourselves, and
/// Windows' synthesizer, which would play every pad a second time as a piano.
inline bool isNoFallback(const std::string& port)
{
    return sharesName(port, "Midi Through") || sharesName(port, "Microsoft GS Wavetable");
}

/// The saved port, else a CrossPad, else the first fit for a fallback; -1 for
/// none.
inline int choosePort(const std::vector<std::string>& ports, const std::string& saved)
{
    for (const std::string& name : {saved, std::string("CrossPad")})
        for (size_t i = 0; i < ports.size(); ++i)
            if (sharesName(ports[i], name)) return (int)i;
    for (size_t i = 0; i < ports.size(); ++i)
        if (!isNoFallback(ports[i])) return (int)i;
    return -1;
}

} // namespace midi_devices
