#pragma once
/**
 * @file Port.hpp
 * @brief What carries MIDI messages between a view and the CrossPad it shows.
 */
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace twin {

/// No message of the protocol is longer (the board's are up to 360 bytes);
/// one that is, is not read. What a port brings is another program's: every
/// reader here checks it before use.
constexpr size_t kMaxMessage = 1024;

class Port {
public:
    /// A whole message, up to kMaxMessage bytes, on the port's own thread.
    using Receive = std::function<void(const uint8_t* d, size_t n)>;
    virtual ~Port() = default;
    virtual void send(const uint8_t* d, size_t n) = 0;
    /// Still there; asked about once a second.
    virtual bool alive() = 0;
    /// What it is connected to, for a person.
    virtual std::string name() const = 0;
};

/// The CrossPad's own USB MIDI port ("Crosspad", "Crosspad MIDI 1"; not the
/// "MIDI+Serial" of its second USB) whose name contains @p match, any case.
/// Null when there is none, or with @p busy set when it does not open: Windows
/// gives a port to one program.
/// A CrossPad is on a MIDI port now.
bool midiPortThere();
std::unique_ptr<Port> openMidiPort(const std::string& match, Port::Receive receive, bool& busy);

/// SysEx messages over a socket, F0 to F7 one after another: a simulator that
/// plays the CrossPad (SimBoard.hpp). @p address "<host>:<port>".
std::unique_ptr<Port> openTcpPort(const std::string& address, Port::Receive receive);
/// The other end: waits on 127.0.0.1:@p port, one connection at a time.
std::unique_ptr<Port> listenTcpPort(uint16_t port, Port::Receive receive);

} // namespace twin
