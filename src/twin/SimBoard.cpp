/**
 * @file SimBoard.cpp
 * @brief See SimBoard.hpp.
 */
#include "twin/SimBoard.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "crosspad_app.hpp"
#include "hal/hal.h"
#include "pc_stubs/GuiThread.hpp"
#include "twin/Lockstep.hpp"
#include "twin/Port.hpp"
#include "crosspad/event/IEventBus.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad-gui/twin/twin_mirror.h"
#include "crosspad-gui/twin/twin_state.h"

namespace sim_board {

namespace {

std::unique_ptr<twin::Port> s_port;

/* As the firmware's companion channel answers (platform-idf
 * companion_sysex.cpp): 200 bytes a chunk, a line end after the text. */
void reply(std::string text) {
    text += "\r\n";
    for (size_t at = 0; at < text.size(); at += 200) {
        const std::string part = text.substr(at, 200);
        std::string m = {'\xF0', 0x7D, 0x1F, (char)(at + 200 < text.size() ? 0x02 : 0x03)};
        for (char c : part) m += (uint8_t)c < 0x80 ? c : '?';
        m += '\xF7';
        s_port->send(reinterpret_cast<const uint8_t*>(m.data()), m.size());
    }
}

void answer(const std::string& verb) {
    auto* cfg = crosspad::CrosspadSettings::getInstance();
    if (verb == "TWIN_HELLO") {
        reply("TWIN_HELLO proto=" + std::to_string(twin_state::kProtocol) + " src=simulator ver=simulator");
    } else if (verb == "TWIN_STATE") {
        reply(twin::state());
    } else if (verb.rfind("TWIN_SETTINGS ", 0) == 0 && cfg) {
        const std::string all = twin_state::settings_text(*cfg);
        const size_t at = (size_t)std::atoi(verb.c_str() + 14);
        reply("TWIN_SETTINGS " + std::to_string(all.size()) + " " + std::to_string(at) + " " +
              (at < all.size() ? all.substr(at, 400) : ""));
    } else {
        reply("ERR unsupported_companion_command");
    }
}

void send(const uint8_t* f, size_t n) { s_port->send(f, n); }

void receive(const uint8_t* d, size_t n) {
    if (n < 6 || d[1] != 0x7D || d[2] != 0x1F) return;
    const std::string verb(reinterpret_cast<const char*>(d + 4), n - 5);
    if (d[3] == 0x04 && verb.rfind("TWIN ", 0) == 0) twin_mirror_enable(verb == "TWIN 1");
    if (d[3] == 0x01)
        pc_gui::post([](void* v) {
            std::unique_ptr<std::string> s(static_cast<std::string*>(v));
            answer(*s);
        }, new std::string(verb));
}

} // namespace

void start() {
    const char* port = std::getenv("CROSSPAD_TWIN_LISTEN");
    if (!port || !*port) return;
    twin_mirror_attach(sdl_hal_get_mouse());
    twin_mirror_attach(sdl_hal_get_encoder());
    auto& bus = crosspad::getEventBus();
    bus.subscribe(crosspad::EventType::PadPressed, [](const void* e, crosspad::EventType, void*) {
        const auto* p = static_cast<const crosspad::PadPressedData*>(e);
        twin_mirror_pad(p->padIdx, p->velocity);
    });
    bus.subscribe(crosspad::EventType::PadReleased, [](const void* e, crosspad::EventType, void*) {
        twin_mirror_pad(static_cast<const crosspad::PadReleasedData*>(e)->padIdx, 0);
    });
    s_port = twin::listenTcpPort((uint16_t)std::atoi(port), receive);
    if (!s_port) { printf("[twin] cannot listen on %s\n", port); return; }
    printf("[twin] playing the CrossPad on 127.0.0.1:%s\n", port);
    // The firmware's MIDI task: a millisecond a turn.
    std::thread([] {
        for (;;) {
            twin_mirror_pump(s_port->alive() ? send : nullptr);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }).detach();
}

} // namespace sim_board
