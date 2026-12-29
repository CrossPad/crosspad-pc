/**
 * @file PcPlatformStubs.cpp
 * @brief PC platform stubs: interface implementations + singleton getters + globals
 *
 * Provides all platform-specific implementations required by crosspad-core
 * and crosspad-gui for the desktop (PC) simulator.
 */

#include <optional>
#include <cstdint>
#include <cstdio>
#include <chrono>
#include "crosspad/live/BoardModel.hpp"
#include "crosspad/settings/InfoRowTable.hpp"

#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <filesystem>
#include <mutex>

#include "lvgl.h"

#ifndef CROSSPAD_CORE_REV
#define CROSSPAD_CORE_REV "unknown"
#endif
#ifndef CROSSPAD_GUI_REV
#define CROSSPAD_GUI_REV "unknown"
#endif
#ifndef CROSSPAD_PC_VERSION
#define CROSSPAD_PC_VERSION "dev"
#endif
#include "src/misc/lv_timer_private.h"


// crosspad-core interfaces (BEFORE Windows.h to avoid ERROR macro conflict)
#include "crosspad/platform/CrosspadPlatformInit.hpp"
#include "JsonFile.hpp"
#include "pc_stubs/GuiThread.hpp"
#include "crosspad_app.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/platform/PlatformCapabilities.hpp"
#include "crosspad/platform/IClock.hpp"
#include "crosspad/midi/IMidiOutput.hpp"
// NullMidiOutput no longer instantiated here — PlatformServices provides default
#include "crosspad/synth/IAudioOutput.hpp"
#include "crosspad/synth/IAudioInput.hpp"
#include "crosspad/synth/ISynthEngine.hpp"
#include "crosspad/led/ILedStrip.hpp"
#include "crosspad/settings/IKeyValueStore.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad/settings/ISettingsUI.hpp"
#include "crosspad/status/CrosspadStatus.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/pad/PadLedController.hpp"
#include "crosspad/pad/PadAnimator.hpp"

// Windows.h AFTER crosspad headers (its ERROR macro conflicts with AnimType::ERROR)
#ifdef _MSC_VER
#include <Windows.h>
#else
#include <unistd.h>
#endif

// PC platform API
#include "pc_stubs/pc_platform.h"
#ifndef __EMSCRIPTEN__
#include "pc_stubs/PcPower.hpp"
#include "pc_stubs/PcHostStats.hpp"
#include "pc_stubs/PcExePath.hpp"
#endif

// crosspad-gui interfaces
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "hal/hal.h"

#include "pc_stubs/PcEventBus.hpp"
#include "twin/Lockstep.hpp"
#include "crosspad-gui/twin/app_feed.h"

using namespace crosspad;

// =============================================================================
// The simulator's settings and status, handed to crosspad_platform_init()
// =============================================================================

CrosspadSettings* settings = nullptr;
CrosspadStatus status;

// Forward declarations — defined after anonymous namespace
std::string pc_platform_resolve_sdcard_path(const std::string& virtualPath);
std::string pc_platform_get_sdcard_path();

// =============================================================================
// PcClock — IClock via std::chrono
// =============================================================================

std::string pc_platform_find_assets()
{
    namespace fs = std::filesystem;
    fs::path exeDir;
#ifndef __EMSCRIPTEN__
    const std::string exe = pc_exe_path();
    if (!exe.empty()) exeDir = fs::u8path(exe).parent_path();
#endif

    std::vector<fs::path> candidates;
    if (!exeDir.empty()) {
        candidates = {
            exeDir / "assets",                                   // bin/, the Windows packages
            exeDir / ".." / "Resources" / "assets",              // CrossPad.app
            exeDir / ".." / "share" / "crosspad" / "assets",     // .deb, AppImage
            exeDir / ".." / "lib" / "crosspad-gui" / "assets",   // a binary in a bare checkout
        };
    }
    if (const char* env = std::getenv("CROSSPAD_ASSETS")) candidates.emplace_back(env);
    std::error_code ec;
    candidates.push_back(fs::current_path(ec) / "lib" / "crosspad-gui" / "assets");

    for (const fs::path& candidate : candidates) {
        if (!fs::is_directory(candidate, ec)) continue;
        std::string dir = fs::canonical(candidate, ec).string();
        for (char& c : dir) { if (c == '\\') c = '/'; }
        return dir + "/";
    }
    return {};
}

namespace {

class PcClock : public IClock {
public:
    PcClock() : start_(std::chrono::steady_clock::now()) {}

    int64_t getTimeUs() override {
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::microseconds>(now - start_).count();
    }

private:
    std::chrono::steady_clock::time_point start_;
};

// =============================================================================
// PcLedStrip — 16 virtual LEDs, lit from any task and read by the window
// =============================================================================

class PcLedStrip : public ILedStrip {
public:
    void begin() override {}

    void setPixel(uint16_t idx, RgbColor color) override {
        if (idx < PIXEL_COUNT) pixels_[idx] = color;
    }

    void refresh() override {}
    void lock() override { mutex_.lock(); }
    void unlock() override { mutex_.unlock(); }

    uint16_t getPixelCount() const override { return PIXEL_COUNT; }

    RgbColor getPixel(uint16_t idx) const override {
        std::lock_guard<std::recursive_mutex> guard(mutex_);
        return (idx < PIXEL_COUNT) ? pixels_[idx] : RgbColor(0, 0, 0);
    }

private:
    mutable std::recursive_mutex mutex_;
    static constexpr uint16_t PIXEL_COUNT = 16;
    RgbColor pixels_[PIXEL_COUNT]{};
};

// =============================================================================
// PcKeyValueStore — IKeyValueStore backed by ~/.crosspad/preferences.json
// =============================================================================

class PcKeyValueStore : public IKeyValueStore {
public:
    bool init() override {
        profileDir_ = resolveProfileDir();
        filePath_ = profileDir_ + "/preferences.json";

        // Ensure ~/.crosspad/ and ~/.crosspad/cache/ exist
        std::filesystem::create_directories(profileDir_);
        std::filesystem::create_directories(profileDir_ + "/cache");

        load();
        printf("[KVStore] Profile dir: %s\n", profileDir_.c_str());
        return true;
    }

    void saveBool(const char* ns, const char* key, bool value) override { save(ns, key, value); }

    void saveU8(const char* ns, const char* key, uint8_t value) override { save(ns, key, value); }

    void saveI32(const char* ns, const char* key, int32_t value) override { save(ns, key, value); }

    bool readBool(const char* ns, const char* key, bool defaultVal) override {
        return read(ns, key, defaultVal) != 0;
    }

    uint8_t readU8(const char* ns, const char* key, uint8_t defaultVal) override {
        return static_cast<uint8_t>(read(ns, key, defaultVal));
    }

    int32_t readI32(const char* ns, const char* key, int32_t defaultVal) override {
        return read(ns, key, defaultVal);
    }

    void eraseAll() override {
        std::lock_guard<std::mutex> lock(mutex_);
        store_.clear();
        changed();
    }

    /// Any thread.
    void flush() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!dirty_) return;
        dirty_ = false;
        JsonDocument doc;
        for (const auto& [key, value] : store_) doc[key] = value;
        writeJsonFile(filePath_, doc);
    }

    const std::string& getProfileDir() const { return profileDir_; }

private:
    std::mutex mutex_;   ///< the store and dirty_: workers save too
    bool dirty_ = false;
    std::map<std::string, int32_t> store_;
    std::string profileDir_;
    std::string filePath_;

    std::string makeKey(const char* ns, const char* key) {
        return std::string(ns) + "/" + key;
    }

    static std::string resolveProfileDir() { return pc_platform_resolve_profile_dir(); }

    void load() {
        std::ifstream f(filePath_);
        if (!f.is_open()) return;

        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, f);
        if (err) {
            printf("[KVStore] Failed to parse %s: %s\n", filePath_.c_str(), err.c_str());
            return;
        }

        for (JsonPair kv : doc.as<JsonObject>()) {
            store_[kv.key().c_str()] = kv.value().as<int32_t>();
        }
        printf("[KVStore] Loaded %zu keys from %s\n", store_.size(), filePath_.c_str());
    }

    void save(const char* ns, const char* key, int32_t value) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto [it, isNew] = store_.try_emplace(makeKey(ns, key), value);
        if (!isNew && it->second == value) return;
        it->second = value;
        changed();
    }

    int32_t read(const char* ns, const char* key, int32_t defaultVal) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = store_.find(makeKey(ns, key));
        return it != store_.end() ? it->second : defaultVal;
    }

    /// All the settings are saved one after another: one write for them, in
    /// the UI's next pass.
    void changed() {
        if (dirty_) return;
        dirty_ = true;
        pc_gui::post([this] { flush(); });
    }
};

// =============================================================================
// PcGuiPlatform — IGuiPlatform for desktop
// =============================================================================

static PcMeters s_meters;

/// The meters of the CrossPad this one shows; nothing when it shows none.
static std::optional<crosspad::live::Meters> boardMeters()
{
    const auto& board = crosspad::live::boardModel();
    if (!board.live()) return std::nullopt;
    return board.meters();
}

class PcGuiPlatform : public crosspad_gui::IGuiPlatform {
public:
    PcGuiPlatform() : start_(std::chrono::steady_clock::now()) {
        initAssetPath();
    }

    /* While a CrossPad is followed, its platform as TWIN_STATE reports it: the
     * apps show the rows and states it would. The twin never drives them. */
    bool usbAudioSupported() override { return twin::realBoard(); }
    bool usbTransferSupported() override { return twin::realBoard(); }
    bool audioRouteSupported() override { return twin::realBoard(); }
    bool getAudioRoute(crosspad_gui::AudioRouteState& out) override { return twin::audioRoute(&out); }
    bool hasStmConfigWrite() override { return twin::stmConfig(); }
    crosspad_gui::HeapStats getHeapStats() override {
        uint8_t r = 0, p = 0;   // the board's, while following one
        if (twin::heap(&r, &p)) return {100u - r, 100u, 100u - p, 100u};
        lv_mem_monitor_t ui;
        lv_mem_monitor(&ui);
#ifndef __EMSCRIPTEN__
        const PcHostStats h = pc_host_stats();
        return {(size_t)h.ramFree, (size_t)h.ramTotal, ui.free_size, ui.total_size};
#else
        return {ui.free_size, ui.total_size, ui.free_size, ui.total_size};
#endif
    }

#ifndef __EMSCRIPTEN__
    crosspad_gui::PowerSource getPowerSource() override {
        if (crosspad_gui::app_feed::following()) return {};   // the CrossPad's battery
        const PcPowerReading r = pc_power_source();
        return {r.noBattery, r.onMains};
    }

    crosspad_gui::VoiceMeter getVoiceMeter() override {
        crosspad_gui::VoiceMeter m;
        if (const auto b = boardMeters()) {
            m.active = b->voices; m.streaming = b->streaming; m.limit = b->limit; m.full = b->full;
            m.unlimited = b->unlimited;
            return m;
        }
        // An older CrossPad does not tell: none is better than this computer's.
        if (!s_meters.voices || crosspad_gui::app_feed::following()) return m;
        const unsigned n = s_meters.voices();
        m.active = (uint8_t)(n > 255 ? 255 : n);
        m.unlimited = true;
        return m;
    }

    crosspad_gui::DspLoad getDspLoad() override {
        crosspad_gui::DspLoad d;
        unsigned avg = 0, gaps = 0;
        if (const auto b = boardMeters()) {
            d.avgPct = d.peakPct = b->renderPct;
            d.overruns = b->overruns;
            d.measured = true;
            return d;
        }
        if (crosspad_gui::app_feed::following() || !s_meters.dspLoad || !s_meters.dspLoad(&avg, &gaps)) return d;
        d.avgPct = (uint8_t)(avg > 255 ? 255 : avg);
        d.peakPct = d.avgPct;
        d.overruns = gaps;
        d.measured = true;
        return d;
    }
#endif

    crosspad_gui::PerfStats getPerfStats() override {
        crosspad_gui::PerfStats ps = {};
        if (const auto b = boardMeters()) {
            ps.fps = b->fps; ps.cpu0_pct = b->cpu0; ps.cpu1_pct = b->cpu1;
            ps.dsp_pct = b->dspPct; ps.dsp_overruns = b->overruns;
            ps.sram_free_kb = b->sramFreeKb; ps.sram_min_kb = b->sramMinKb;
            ps.psram_free_kb = b->psramFreeKb; ps.psram_block_kb = b->psramBlockKb;
            return ps;
        }

        ps.fps = framesPerSecond();

        /* The board's meters, each fed with its counterpart here. PSRAM is
         * what LVGL allocates from there; here it has a pool of its own. */
        const crosspad_gui::HeapStats heap = getHeapStats();
        const auto usedPct = [](size_t free, size_t total) {
            return total ? (uint32_t)((uint64_t)(total - free) * 100 / total) : 0u;
        };
        ps.sram_pct = usedPct(heap.sram_free, heap.sram_total);
        ps.psram_pct = usedPct(heap.psram_free, heap.psram_total);
        ps.sram_free_kb = (uint32_t)(heap.sram_free / 1024);
        if (!sramMinKb_ || ps.sram_free_kb < sramMinKb_) sramMinKb_ = ps.sram_free_kb;
        ps.sram_min_kb = sramMinKb_;
        lv_mem_monitor_t ui;
        lv_mem_monitor(&ui);
        ps.psram_free_kb = (uint32_t)(ui.free_size / 1024);
        ps.psram_block_kb = (uint32_t)(ui.free_biggest_size / 1024);

#ifndef __EMSCRIPTEN__
        /* Core 1 is LVGL's on the board, core 0 has the audio and the rest. */
        const PcHostStats h = pc_host_stats();
        ps.cpu0_pct = h.restCpuPct;
        ps.cpu1_pct = h.uiCpuPct;
#else
        ps.cpu1_pct = 100 - lv_timer_get_idle();
#endif
        unsigned peak = 0, gaps = 0;
        if (s_meters.dspPeak && s_meters.dspPeak(&peak, &gaps)) {
            ps.dsp_pct = peak;
            ps.dsp_overruns = gaps;
        }
        return ps;
    }

    uint32_t millis() override {
        auto now = std::chrono::steady_clock::now();
        return static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now - start_).count());
    }

    const char* assetPathPrefix() override {
        return assetPrefix_.c_str();
    }

    // The explorer's card paths, under the folder mounted as the SD card.
    std::string storagePath(const std::string& path) override {
        return pc_platform_resolve_sdcard_path(path);
    }

    // LVGL has no OS layer here: a call from another thread is queued for
    // the LVGL thread, never let into lv_async_call() itself.
    void postToGui(lv_async_cb_t cb, void* user_data) override {
        pc_gui::post(cb, user_data);
    }

    lv_indev_t* getNavigationEncoder() override {
        return sdl_hal_get_encoder();
    }

    void delayMs(uint32_t ms) override {
        // The power-off button waits between its tries; here the first one took.
        if (crosspad_app_quitting()) return;
#ifdef _MSC_VER
        Sleep(ms);
#else
        usleep(ms * 1000);
#endif
    }

    void sendPowerOff() override {
        if (crosspad_gui::app_feed::following()) return;   // the CrossPad went off, not its view
        printf("[PC] Power off requested (exiting)\n");
        crosspad_app_quit();
    }

private:
    std::chrono::steady_clock::time_point start_;
    std::string assetPrefix_ = "C:/";
    uint32_t sramMinKb_ = 0;       ///< the lowest free memory seen

    /// Frames drawn a second, since the previous call. A still screen draws none.
    uint32_t framesPerSecond() {
        static uint32_t frames = 0;
        static lv_display_t* counted = nullptr;
        static uint32_t since = 0, last = 0;
        lv_display_t* disp = lv_display_get_default();
        if (disp && disp != counted) {
            counted = disp;
            lv_display_add_event_cb(disp, [](lv_event_t*) { ++frames; }, LV_EVENT_RENDER_READY, nullptr);
            frames = 0;
            since = lv_tick_get();
        }
        const uint32_t ms = lv_tick_elaps(since);
        if (ms < 200) return last;
        last = (frames * 1000 + ms / 2) / ms;
        frames = 0;
        since = lv_tick_get();
        return last;
    }

    void initAssetPath() {
        const std::string dir = pc_platform_find_assets();
        assetPrefix_ = dir.empty() ? "C:/" : dir;
    }
};

// =============================================================================
// Static singletons
// =============================================================================

static PcClock          s_clock;
static PcLedStrip       s_ledStrip;
static PcEventBus       s_eventBus;
static PcKeyValueStore  s_kvStore;
static PcGuiPlatform    s_guiPlatform;

static PadLedController s_padLedController;
static PadAnimator      s_padAnimator;
static PadManager       s_padManager;

// What IN 1/2 and IN 3/4 hear (audio/AudioDevices.cpp)
static IAudioInput*  s_audioInputs[2] = { nullptr, nullptr };

static bool s_initialized = false;

} // anonymous namespace

// =============================================================================
// ISettingsUI — PC implementation
// =============================================================================

static void (*s_goHomeFn)() = nullptr;  // set via pc_platform_set_go_home()

class PcSettingsUI : public crosspad::ISettingsUI {
public:
    void saveSettings() override {
        if (settings) {
            settings->saveTo(s_kvStore);
        }
    }
    void exitToHome() override {
        if (s_goHomeFn) s_goHomeFn();
    }
    const char* getPlatformName() override { return "PC Simulator"; }
    const char* getPlatformInfo() override {
        return s_kvStore.getProfileDir().c_str();
    }

    /// Backup lands in whatever directory is mounted as the emulated SD slot.
    /// Unlike the device there is no fixed "/sdcard" — SettingsIo goes through
    /// stdio, so the UI needs the real host path. No card mounted means no
    /// backup actions, which is exactly what a device without an SD card does.
    const char* getBackupDir() override {
        const std::string& root = pc_platform_get_sdcard_path();
        return root.empty() ? nullptr : root.c_str();
    }

    int getInfoRowCount() override { buildInfoRows(); return s_info.count(); }

    bool getInfoRow(int idx, const char** label, const char** value) override {
        buildInfoRows();
        return s_info.get(idx, label, value);
    }

private:
    static inline crosspad::InfoRowTable s_info;

    static void buildInfoRows() {
        if (!s_info.beginBuild()) return;
        s_info.add("Simulator", "%s", CROSSPAD_PC_VERSION);
        s_info.add("Built", "%s %s", __DATE__, __TIME__);
        s_info.add("crosspad-core", "%s", CROSSPAD_CORE_REV);
        s_info.add("crosspad-gui", "%s", CROSSPAD_GUI_REV);
        s_info.add("LVGL", "%d.%d.%d", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
                   LVGL_VERSION_PATCH);
        // Installed apps with the commit and pin they were built from — same
        // table the --versions flag prints and the firmware reports over CDC.
        s_info.addAppVersions();

        const std::string& sd = pc_platform_get_sdcard_path();
        s_info.add("SD slot", "%s", sd.empty() ? "not mounted" : sd.c_str());
    }
};

static PcSettingsUI s_pcSettingsUI;

void pc_platform_set_go_home(void (*fn)()) {
    s_goHomeFn = fn;
}

// =============================================================================
// LED color accessor for STM32 emulator window
// =============================================================================

crosspad::RgbColor pc_get_led_color(uint16_t idx) {
    const auto& board = crosspad::live::boardModel();   // the CrossPad's own, where one is shown
    if (idx < 16 && board.live()) {
        const auto leds = board.leds();
        return {leds.rgb[idx][0], leds.rgb[idx][1], leds.rgb[idx][2]};
    }
    return s_ledStrip.getPixel(idx);
}

// =============================================================================
// PC platform initialization — call from main() before GUI
// =============================================================================

extern "C" void pc_platform_init() {
    if (s_initialized) return;
    s_initialized = true;

    // Settings pointer for global access
    settings = CrosspadSettings::getInstance();

    // Common crosspad-core initialization (populates PlatformServices)
    crosspad::CrosspadPlatformConfig config;
    config.eventBus        = &s_eventBus;
    config.clock           = &s_clock;
    config.ledStrip        = &s_ledStrip;
    config.midiOutput      = crosspad::getPlatformServices().midiOutput;  // NullMidiOutput from PlatformServices
    config.padManager      = &s_padManager;
    config.padLedController = &s_padLedController;
    config.padAnimator     = &s_padAnimator;
    config.kvStore         = &s_kvStore;
    config.settings        = settings;
    config.status          = &status;

    crosspad::crosspad_platform_init(config);

    // While an animation owns the pads the LED controller stands aside, and
    // repaints them when it ends -- the board's wiring (CrosspadPlatform.cpp).
    s_padAnimator.setAnimationStateCallback([](bool active) {
        if (active) s_padLedController.setAnimating(true);
        else        s_padLedController.stopAnimation();
    });

    // Register GUI platform (crosspad-gui specific, not in crosspad-core)
    crosspad_gui::setGuiPlatform(&s_guiPlatform);

    // Register settings UI callback
    crosspad::setSettingsUI(&s_pcSettingsUI);

    // Declare base platform capabilities (MIDI/Audio added later via PlatformServices setters)
    using crosspad::Capability;
    crosspad::setPlatformCapabilities(
        Capability::Pads | Capability::Leds | Capability::Encoder |
        Capability::Display | Capability::Persistence);

#ifndef __EMSCRIPTEN__
    pc_power_start();
#endif

    // Register PC HTTP client (WinHTTP on Windows)
    pc_http_client_init();

    printf("[PC] Platform stubs initialized\n");
}

// =============================================================================
// PC-specific device management (dual outputs/inputs not in PlatformServices)
// =============================================================================

void pc_platform_set_audio_input(int index, IAudioInput* input) {
    if (index >= 0 && index < 2) {
        s_audioInputs[index] = input;
    }
}

crosspad::IAudioInput* pc_platform_get_audio_input(int index) {
    if (index >= 0 && index < 2) return s_audioInputs[index];
    return nullptr;
}

crosspad::ISynthEngine* pc_platform_get_synth_engine() {
    return crosspad::getPlatformServices().synthEngine;
}

void pc_platform_flush_settings() { s_kvStore.flush(); }

// Save current settings to ~/.crosspad/preferences.json
void pc_platform_save_settings() {
    if (settings) {
        settings->saveTo(s_kvStore);
    }
}

/// CROSSPAD_PROFILE_DIR names the whole profile directory (preferences,
/// device_preferences, mixer_state, cache): a test instance points it at a
/// scratch directory and never rewrites the user's files.
std::string pc_platform_resolve_profile_dir() {
    if (const char* dir = std::getenv("CROSSPAD_PROFILE_DIR"); dir && *dir)
        return dir;
#ifdef _MSC_VER
    const char* userProfile = std::getenv("USERPROFILE");
    if (userProfile) return std::string(userProfile) + "/.crosspad";
#endif
    const char* home = std::getenv("HOME");
    if (home) return std::string(home) + "/.crosspad";
    return ".crosspad";
}

// Get user profile directory (~/.crosspad)
const char* pc_platform_get_profile_dir() {
    return s_kvStore.getProfileDir().c_str();
}

// Auto-update check setting (PC-only, persisted in preferences.json)
bool pc_platform_get_auto_check_updates() {
    // A view of a CrossPad (twin/Follow.hpp) is no simulator to look after ...
    return !crosspad_gui::app_feed::following() && s_kvStore.readBool("cfg_system", "auto_check_upd", true);
}

void pc_platform_set_auto_check_updates(bool enabled) {
    s_kvStore.saveBool("cfg_system", "auto_check_upd", enabled);
}

bool pc_platform_get_show_prereleases() {
    return s_kvStore.readBool("cfg_system", "show_prerel", false);
}

void pc_platform_set_show_prereleases(bool enabled) {
    s_kvStore.saveBool("cfg_system", "show_prerel", enabled);
}

// USB/UART auto-connect setting (PC-only, persisted in preferences.json)
bool pc_platform_get_usb_autoconnect() {
    // ... and leaves the CrossPad's serial port to others.
    return !crosspad_gui::app_feed::following() && s_kvStore.readBool("cfg_system", "usb_autoconn", true);
}

void pc_platform_set_usb_autoconnect(bool enabled) {
    s_kvStore.saveBool("cfg_system", "usb_autoconn", enabled);
}

// =============================================================================
// Virtual SD card path management
// =============================================================================

static std::string s_sdcardRoot;
static std::mutex s_sdcardMutex;   // the SD slot writes it on the UI thread; workers read it

void pc_platform_set_sdcard_path(const std::string& path) {
    std::unique_lock<std::mutex> lock(s_sdcardMutex);
    s_sdcardRoot = path;

    // Normalize backslashes
    for (char& c : s_sdcardRoot) {
        if (c == '\\') c = '/';
    }
    // Remove trailing slash
    if (!s_sdcardRoot.empty() && s_sdcardRoot.back() == '/') {
        s_sdcardRoot.pop_back();
    }

    if (!s_sdcardRoot.empty()) {
        // Create standard CrossPad directory structure
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::create_directories(s_sdcardRoot + "/crosspad/kits", ec);
        fs::create_directories(s_sdcardRoot + "/crosspad/recordings", ec);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
        /* The computer's own files where the browsers can reach them: the
         * home folder as /Computer in the card's root, a link, made once.
         * A sample picked there is played from where it lies; one dropped on
         * the window is copied onto the card instead (DropFiles.cpp). Not in
         * the copy of a connected CrossPad's card: what is read there is named
         * over a port (pc_platform_resolve_sdcard_path()). */
        const char* home = std::getenv("HOME");
        const std::string link = s_sdcardRoot + "/Computer";
        if (home && *home && !crosspad_gui::app_feed::following() && !fs::exists(fs::symlink_status(link, ec)))
            fs::create_directory_symlink(home, link, ec);
#endif
        printf("[SDCard] Mounted: %s\n", s_sdcardRoot.c_str());
    } else {
        printf("[SDCard] Unmounted\n");
    }

    // Update CrosspadStatus — drives status bar SD icon (status_bar.cpp checks stm32.sdDetected)
    status.stm32.sdDetected = !s_sdcardRoot.empty();
    status.sdCardDetected   = !s_sdcardRoot.empty();
}

std::string pc_platform_get_sdcard_path() {
    std::lock_guard<std::mutex> lock(s_sdcardMutex);
    return s_sdcardRoot;
}

std::string pc_platform_resolve_sdcard_path(const std::string& virtualPath) {
    const std::string root = pc_platform_get_sdcard_path();
    if (root.empty()) return virtualPath;

    // The board's "/" is its card: "/crosspad/..." and whatever else is in
    // the card's root are the card's here too, so that browsing up from a
    // folder ends there and not in the computer's own root. A path that is
    // already the computer's passes through.
    if (virtualPath.empty() || virtualPath[0] != '/' || virtualPath.compare(0, root.size(), root) == 0) {
        return virtualPath;
    }
    // A view of a connected CrossPad has that one's card and nothing of the computer's: what it is
    // asked to look at came over a port.
    static const std::string assets = pc_platform_find_assets();
    if (crosspad_gui::app_feed::following() && (assets.empty() || virtualPath.compare(0, assets.size(), assets) != 0)) {
        return root + virtualPath;
    }
    const std::string top = virtualPath.substr(0, virtualPath.find('/', 1));
    std::error_code ec;
    if (top == "/" || virtualPath.compare(0, 9, "/crosspad") == 0 || std::filesystem::exists(root + top, ec)) {
        return root + virtualPath;
    }
    return virtualPath;
}

void pc_platform_set_meters(const PcMeters& meters) { s_meters = meters; }
