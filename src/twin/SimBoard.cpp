/**
 * @file SimBoard.cpp
 * @brief See SimBoard.hpp.
 */
#include "twin/SimBoard.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "crosspad_app.hpp"
#include "freertos/task.h"
#include "hal/hal.h"
#include "pc_stubs/GuiThread.hpp"
#include "twin/Lockstep.hpp"
#include "twin/Port.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad/CrosspadCoreVersion.hpp"
#include "crosspad/live/CardServer.hpp"
#include "crosspad/live/InputWire.hpp"
#include "crosspad/util/Crc32.hpp"
#include "crosspad-gui/CrosspadGuiVersion.hpp"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/components/ui_modal.h"
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad-gui/twin/remote_input.h"
#include "crosspad-gui/twin/state_feed.h"
#include "crosspad-gui/twin/twin_mirror.h"
#include "pc_stubs/pc_platform.h"
#ifdef USE_AUDIO
#include "crosspad-sampler/logic/kit_load_task.hpp"
#endif
#include "crosspad-gui/twin/twin_state.h"

namespace sim_board {

namespace {

std::unique_ptr<twin::Port> s_port;
std::string s_root;                        // the folder that is the card
std::unique_ptr<crosspad::live::CardServer> s_card;
bool s_takesInput = true;
std::atomic<bool> s_guarded{false};        // a question for a hand alone, as the firmware's USB prompt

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
        reply("TWIN_HELLO proto=" + std::to_string(twin_state::kProtocol) + " src=simulator ver=simulator caps=" + (s_card ? "state,files" : "state") + (s_takesInput ? ",input" : ""));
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

/* ── the card ──────────────────────────────────────────────────────────── */

/* The firmware hears of every file closed; here the folder is looked through
 * twice a second, which also finds what another program put there. */
void lookThrough() {
    namespace fs = std::filesystem;
    using Files = std::map<std::string, std::pair<uint64_t, fs::file_time_type>>;
    static Files before;
    static bool first = true;
    Files now;
    std::error_code ec;
    for (const char* top : {"/SONGS", "/crosspad"})
        for (fs::recursive_directory_iterator it(fs::u8path(s_root + top), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e;
            if (it->is_regular_file(e)) now[it->path().generic_u8string()] = {it->file_size(e), it->last_write_time(e)};
        }
    if (!first) {
        for (const auto& [path, f] : now) {
            const auto was = before.find(path);
            if (was == before.end() || was->second != f) s_card->written(path.c_str(), (uint32_t)f.first);
        }
        for (const auto& [path, f] : before) if (!now.count(path)) s_card->removed(path.c_str());
    }
    first = false;
    before.swap(now);
}

void cardTask(void*) {
    for (int turn = 0;; ++turn) {
        if (turn % 100 == 0) lookThrough();
        if (!twin_mirror_active()) s_card->stop();
        while (s_card->work()) {}
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void send(const uint8_t* f, size_t n) { s_port->send(f, n); }

void receive(const uint8_t* d, size_t n) {
    if (n < 6 || d[1] != 0x7D || d[2] != 0x1F) return;
    const std::string verb(reinterpret_cast<const char*>(d + 4), n - 5);
    if (d[3] == 0x04 && verb.rfind("TWIN ", 0) == 0) twin_mirror_enable(verb == "TWIN 1");
    if (d[3] == 0x04 && verb == "STATE") crosspad_gui::state_feed::again();
    if (d[3] == 0x04 && verb == "DRAFT") crosspad_gui::state_feed::draft();
    if (s_card && d[3] == crosspad::live::kCardSub && twin_mirror_active() && s_card->start()) s_card->onFrame(d, n);
    if (s_takesInput && d[3] == crosspad::live::kInputSub) crosspad_gui::remote_input::receive(d, n);
    if (d[3] == 0x01)
        pc_gui::post([](void* v) {
            std::unique_ptr<std::string> s(static_cast<std::string*>(v));
            answer(*s);
        }, new std::string(verb));
}

/* The pads have many ways in here (mouse, keys, control port, MIDI) and no one
 * place that hears both ends of a press whatever app has them: compared, turn
 * by turn, with what they were. How hard is not to be had this way. */
void mirrorPads() {
    constexpr uint8_t kVelocity = 100;
    static bool down[16];
    static std::mutex turn;               // the port's thread too, for its own pads
    std::lock_guard<std::mutex> l(turn);
    auto& pads = crosspad::getPadManager();
    for (uint8_t i = 0; i < 16; ++i) {
        const bool now = pads.isPadPressed(i);
        if (now == down[i]) continue;
        down[i] = now;
        twin_mirror_pad(i, now ? kVelocity : 0);
    }
}

} // namespace

static const char* s_asked = "none";
const char* asked() { return s_asked; }
void ask() {
    if (s_guarded.exchange(true)) return;
    s_asked = "up";
    lv_indev_t* nav = crosspad_gui::getGuiPlatform().getNavigationEncoder();
    ui_modal_confirm("USB serial mode?", "A computer asks for USB serial mode.", "Allow", "Deny", [](bool yes, void*) {
        s_asked = yes ? "allowed" : "denied";
        s_guarded = false;
    }, nullptr, nav ? lv_indev_get_group(nav) : nullptr);
}

void start() {
    const char* port = std::getenv("CROSSPAD_TWIN_LISTEN");
    if (!port || !*port) return;
    // "off": firmware from before the input channel.
    const char* input = std::getenv("CROSSPAD_TWIN_INPUT");
    s_takesInput = !(input && !strcmp(input, "off"));
    crosspad_gui::remote_input::attach(sdl_hal_get_mouse());
    crosspad_gui::remote_input::attach(sdl_hal_get_encoder());
    crosspad_gui::remote_input::Source hands;
    hands.onDeviceOnly = [] { return s_guarded.load(); };
    hands.pad = [](crosspad::control::PadInput kind, uint8_t pad, uint8_t value) {
        crosspad::control::applyPadInput(crosspad::getPadManager(), kind, pad, value);
        mirrorPads();                     // a press shorter than its turn
    };
    hands.power = [](bool hold) {
        twin_mirror_power(hold);
        if (hold) crosspad_gui::powerToggleQuickSettings();
        else      crosspad_gui::powerBack();
    };
    crosspad_gui::remote_input::start(hands);
    twin_mirror_attach(sdl_hal_get_mouse());
    twin_mirror_attach(sdl_hal_get_encoder());
    crosspad_gui::state_feed::Source source;
#ifdef USE_AUDIO
    source.kitLoad = [](bool& loading, int& percent) {
        loading = crosspad_sampler::kit_load_task_is_loading();
        percent = crosspad_sampler::kit_load_task_progress();
    };
#endif
    source.device = [](crosspad::live::Device& d) {
        d.kit = CROSSPAD_FW_KIT_ID;
        d.version = "simulator";
        d.app = CROSSPAD_FW_STANDALONE_APP;
        d.core = CROSSPAD_CORE_VERSION;
        d.gui = CROSSPAD_GUI_VERSION;
        d.topBar = CROSSPAD_FW_TOP_BAR;
        d.usb = (uint8_t)crosspad::live::UsbProfile::MidiAudio;
        d.card = !s_root.empty();
        d.cardId = crosspad::crc32(0, reinterpret_cast<const uint8_t*>(s_root.data()), s_root.size());
    };
    s_root = pc_platform_get_sdcard_path();
    source.cardRoot = s_root.c_str();     // paths go without the card's folder
    // "off": firmware that has the state channel alone (scripts/live_check.py).
    const char* files = std::getenv("CROSSPAD_TWIN_FILES");
    if (!s_root.empty() && !(files && !strcmp(files, "off")))
        s_card = std::make_unique<crosspad::live::CardServer>(s_root.c_str(), [] { vTaskDelay(pdMS_TO_TICKS(1)); },
                                                              (pc_platform_find_assets() + "docs/instructions.md").c_str());
    crosspad_gui::state_feed::start(source);
    s_port = twin::listenTcpPort((uint16_t)std::atoi(port), receive);
    if (!s_port) { printf("[twin] cannot listen on %s\n", port); return; }
    printf("[twin] playing the CrossPad on 127.0.0.1:%s\n", port);
    // The firmware's MIDI task: a millisecond a turn.
    xTaskCreate([](void*) {
        for (;;) {
            mirrorPads();
            const bool there = s_port->alive();
            twin_mirror_pump(there ? send : nullptr);
            crosspad_gui::remote_input::pump(there ? send : nullptr);
            // Files behind everything else, and no faster than the USB of a CrossPad takes them.
            uint8_t f[crosspad::live::kCardFrame];
            for (int i = 0; s_card && there && i < 2; ++i)
                if (const size_t n = s_card->next(f)) send(f, n);
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }, "sim_board", 0, nullptr, 1, nullptr);
    if (s_card) xTaskCreate(cardTask, "sim_card", 0, nullptr, 1, nullptr);
}

} // namespace sim_board
