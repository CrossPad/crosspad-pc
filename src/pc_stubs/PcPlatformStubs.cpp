/**
 * @file PcPlatformStubs.cpp
 * @brief PC platform stubs: interface implementations + singleton getters + globals
 *
 * Provides all platform-specific implementations required by crosspad-core
 * and crosspad-gui for the desktop (PC) simulator.
 */

#include <cstdint>
#include <cstdio>
#include <chrono>
#include "crosspad/settings/InfoRowTable.hpp"

#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <filesystem>
#include <mutex>

#ifdef USE_FREERTOS
#include "FreeRTOS.h"
#include "portable.h"
#endif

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

#include <ArduinoJson.h>

// crosspad-core interfaces (BEFORE Windows.h to avoid ERROR macro conflict)
#include "crosspad/platform/CrosspadPlatformInit.hpp"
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
#endif

// crosspad-gui interfaces
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "hal/hal.h"

#include "pc_stubs/FreeRtosEventBus.hpp"

using namespace crosspad;

// =============================================================================
// The simulator's settings and status, handed to crosspad_platform_init()
// =============================================================================

#ifdef __EMSCRIPTEN__
/* The board a browser twin follows, as it reports itself (src/wasm/wasm_bridge.cpp). */
extern "C" bool wasm_twin_heap(uint8_t* ramPct, uint8_t* psramPct);
extern "C" bool wasm_twin_audio_route(crosspad_gui::AudioRouteState* out);
extern "C" bool wasm_twin_stm_config(void);
#endif
CrosspadSettings* settings = nullptr;
CrosspadStatus status;

// Forward declarations — defined after anonymous namespace
std::string pc_platform_resolve_sdcard_path(const std::string& virtualPath);
std::string pc_platform_get_sdcard_path();

// =============================================================================
// PcClock — IClock via std::chrono
// =============================================================================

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
// PcLedStrip — ILedStrip no-op stub (16 virtual LEDs)
// =============================================================================

class PcLedStrip : public ILedStrip {
public:
    void begin() override {}

    void setPixel(uint16_t idx, RgbColor color) override {
        if (idx < PIXEL_COUNT) pixels_[idx] = color;
    }

    void refresh() override {}

    uint16_t getPixelCount() const override { return PIXEL_COUNT; }

    RgbColor getPixelColor(uint16_t idx) const {
        return (idx < PIXEL_COUNT) ? pixels_[idx] : RgbColor(0, 0, 0);
    }

private:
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

    void saveBool(const char* ns, const char* key, bool value) override {
        store_[makeKey(ns, key)] = value ? 1 : 0;
        flush();
    }

    void saveU8(const char* ns, const char* key, uint8_t value) override {
        store_[makeKey(ns, key)] = value;
        flush();
    }

    void saveI32(const char* ns, const char* key, int32_t value) override {
        store_[makeKey(ns, key)] = value;
        flush();
    }

    bool readBool(const char* ns, const char* key, bool defaultVal) override {
        auto it = store_.find(makeKey(ns, key));
        return it != store_.end() ? (it->second != 0) : defaultVal;
    }

    uint8_t readU8(const char* ns, const char* key, uint8_t defaultVal) override {
        auto it = store_.find(makeKey(ns, key));
        return it != store_.end() ? static_cast<uint8_t>(it->second) : defaultVal;
    }

    int32_t readI32(const char* ns, const char* key, int32_t defaultVal) override {
        auto it = store_.find(makeKey(ns, key));
        return it != store_.end() ? it->second : defaultVal;
    }

    void eraseAll() override {
        store_.clear();
        flush();
    }

    const std::string& getProfileDir() const { return profileDir_; }

private:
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

    void flush() {
        JsonDocument doc;
        for (auto it = store_.begin(); it != store_.end(); ++it) {
            doc[it->first] = it->second;
        }

        std::ofstream f(filePath_);
        if (!f.is_open()) {
            printf("[KVStore] Failed to write %s\n", filePath_.c_str());
            return;
        }
        serializeJsonPretty(doc, f);
    }
};

// =============================================================================
// PcGuiPlatform — IGuiPlatform for desktop
// =============================================================================

static PcMeters s_meters;

class PcGuiPlatform : public crosspad_gui::IGuiPlatform {
public:
    PcGuiPlatform() : start_(std::chrono::steady_clock::now()) {
        initAssetPath();
    }

#ifdef __EMSCRIPTEN__
    /* The board's platform, as TWIN_STATE reports it: the apps show the rows
     * and states the board would. The twin never drives them. */
    bool usbAudioSupported() override { return true; }
    bool usbTransferSupported() override { return true; }
    bool audioRouteSupported() override { return true; }
    bool getAudioRoute(crosspad_gui::AudioRouteState& out) override { return wasm_twin_audio_route(&out); }
    bool hasStmConfigWrite() override { return wasm_twin_stm_config(); }
#endif
    crosspad_gui::HeapStats getHeapStats() override {
#ifdef __EMSCRIPTEN__
        uint8_t r = 0, p = 0;
        if (wasm_twin_heap(&r, &p)) return {100u - r, 100u, 100u - p, 100u};
#endif
#ifdef USE_FREERTOS
        uint32_t total = configTOTAL_HEAP_SIZE;
        uint32_t free  = (uint32_t)xPortGetFreeHeapSize();
        return {free, total, 0, 0};
#else
        return {32 * 1024 * 1024, 32 * 1024 * 1024, 0, 0};
#endif
    }

#ifndef __EMSCRIPTEN__
    crosspad_gui::PowerSource getPowerSource() override {
        const PcPowerReading r = pc_power_source();
        return {r.noBattery, r.onMains};
    }

    crosspad_gui::HostStats getHostStats() override {
        const PcHostStats h = pc_host_stats();
        return {true, h.cpuPct, h.ramMb};
    }

    crosspad_gui::VoiceMeter getVoiceMeter() override {
        crosspad_gui::VoiceMeter m;
        if (!s_meters.voices) return m;
        const unsigned n = s_meters.voices();
        m.active = (uint8_t)(n > 255 ? 255 : n);
        m.unlimited = true;
        return m;
    }

    crosspad_gui::DspLoad getDspLoad() override {
        crosspad_gui::DspLoad d;
        unsigned avg = 0, gaps = 0;
        if (!s_meters.dspLoad || !s_meters.dspLoad(&avg, &gaps)) return d;
        d.avgPct = (uint8_t)(avg > 255 ? 255 : avg);
        d.peakPct = d.avgPct;
        d.overruns = gaps;
        d.measured = true;
        return d;
    }
#endif

    crosspad_gui::PerfStats getPerfStats() override {
        crosspad_gui::PerfStats ps = {};

        // CPU: LVGL timer idle percentage
        ps.cpu0_pct = 100 - lv_timer_get_idle();

        // FPS: derive from LVGL display refresh timer period
        lv_timer_t * refr = lv_display_get_refr_timer(NULL);
        if (refr && refr->period > 0) {
            ps.fps = 1000 / refr->period;
        }

#ifdef USE_FREERTOS
        uint32_t total = configTOTAL_HEAP_SIZE;
        uint32_t free  = (uint32_t)xPortGetFreeHeapSize();
        ps.sram_pct = total ? ((total - free) * 100 / total) : 0;
#endif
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
#ifdef _MSC_VER
        Sleep(ms);
#else
        usleep(ms * 1000);
#endif
    }

    void sendPowerOff() override {
        printf("[PC] Power off requested (exiting)\n");
        fflush(stdout);
        // What the OS does not clean up -- the desktop's default sink, the
        // pactl null-sinks -- before going, as the window's close does.
        crosspad_app_shutdown();
        // _exit() skips CRT cleanup (atexit, thread join, static destructors)
        // which avoids abort() when detached std::threads are still running.
        _exit(0);
    }

private:
    std::chrono::steady_clock::time_point start_;
    std::string assetPrefix_ = "C:/";

    void initAssetPath() {
        namespace fs = std::filesystem;
        fs::path exeDir;

#ifdef _MSC_VER
        char buf[MAX_PATH];
        DWORD len = GetModuleFileNameA(NULL, buf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            exeDir = fs::path(buf).parent_path();
        }
#elif defined(__linux__)
        char buf[4096];
        ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (len > 0) {
            buf[len] = '\0';
            exeDir = fs::path(buf).parent_path();
        }
#elif defined(__APPLE__)
        char buf[4096];
        uint32_t size = sizeof(buf);
        if (_NSGetExecutablePath(buf, &size) == 0) {
            exeDir = fs::path(buf).parent_path();
        }
#endif

        if (!exeDir.empty()) {
            // Try exe-relative: exe_dir/assets/ (distribution bundle)
            {
                fs::path candidate = exeDir / "assets";
                std::error_code ec;
                if (fs::exists(candidate, ec)) {
                    std::string resolved = fs::canonical(candidate, ec).string();
                    for (char& c : resolved) { if (c == '\\') c = '/'; }
                    assetPrefix_ = resolved + "/";
                    return;
                }
            }
            // Try exe-relative: exe_dir/../lib/crosspad-gui/assets/ (dev layout)
            {
                fs::path candidate = exeDir / ".." / "lib" / "crosspad-gui" / "assets";
                std::error_code ec;
                if (fs::exists(candidate, ec)) {
                    std::string resolved = fs::canonical(candidate, ec).string();
                    for (char& c : resolved) { if (c == '\\') c = '/'; }
                    assetPrefix_ = resolved + "/";
                    return;
                }
            }
        }

        // Fallback: CROSSPAD_ASSETS env var
        const char* envPath = std::getenv("CROSSPAD_ASSETS");
        if (envPath && fs::exists(envPath)) {
            std::string p(envPath);
            for (char& c : p) { if (c == '\\') c = '/'; }
            if (!p.empty() && p.back() != '/') p += '/';
            assetPrefix_ = p;
            return;
        }

        // Fallback: cwd-relative
        {
            std::error_code ec;
            fs::path candidate = fs::current_path(ec) / "lib" / "crosspad-gui" / "assets";
            if (fs::exists(candidate, ec)) {
                std::string resolved = fs::canonical(candidate, ec).string();
                for (char& c : resolved) { if (c == '\\') c = '/'; }
                assetPrefix_ = resolved + "/";
                return;
            }
        }

        // Last resort
        assetPrefix_ = "C:/";
    }
};

// =============================================================================
// Static singletons
// =============================================================================

static PcClock          s_clock;
static PcLedStrip       s_ledStrip;
static FreeRtosEventBus s_eventBus;
static PcKeyValueStore  s_kvStore;
static PcGuiPlatform    s_guiPlatform;

static PadLedController s_padLedController;
static PadAnimator      s_padAnimator;
static PadManager       s_padManager;

// PC-specific: dual audio outputs/inputs (managed by crosspad_app.cpp mixer)
static IAudioOutput* s_audioOutput2 = nullptr;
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
    return s_ledStrip.getPixelColor(idx);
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

void pc_platform_set_audio_output_2(IAudioOutput* audio) {
    s_audioOutput2 = audio;
}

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
    return s_kvStore.readBool("cfg_system", "auto_check_upd", true);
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
    return s_kvStore.readBool("cfg_system", "usb_autoconn", true);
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

    // Map "/crosspad/..." → "<sdcard_root>/crosspad/..."
    if (virtualPath.size() >= 9 && virtualPath.compare(0, 9, "/crosspad") == 0) {
        return root + virtualPath;
    }
    return virtualPath;
}

void pc_platform_set_meters(const PcMeters& meters) { s_meters = meters; }
