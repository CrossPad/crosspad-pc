/**
 * @file crosspad_app.cpp
 * @brief Shared CrossPad application initialization.
 *
 * Extracted from main.cpp so that both the standard main loop and the
 * FreeRTOS main can share the same GUI setup with zero duplication.
 */

#include "crosspad_app.hpp"
#include "DevicePrefs.hpp"

#include <cstdio>
#include <cctype>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <vector>
#include <atomic>
#include <thread>
#include <mutex>
#include <set>
#include <sstream>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <filesystem>
#include <string>

#include "lvgl/lvgl.h"

#include "pc_stubs/pc_platform.h"
#include "pc_stubs/PcApp.hpp"
#include "pc_stubs/GuiThread.hpp"
#include "updater/PcUpdater.hpp"

// crosspad-core
#include "crosspad/app/AppRegistry.hpp"
#include "crosspad/control/AppName.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/platform/PlatformCapabilities.hpp"

// STM32 hardware emulator window
#include "stm32_emu/JackWiring.hpp"
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "remote/RemoteControl.hpp"

// crosspad-gui
#include "crosspad-gui/theme/crosspad_theme.h"
#include "crosspad-gui/styles/styles.h"
#include "crosspad-gui/components/status_bar.h"
#include "crosspad-gui/components/app_launcher.h"
#include "crosspad-gui/components/main_screen.h"
#include "crosspad-gui/components/app_orchestrator.h"
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad-gui/components/volume_overlay.h"
#include "crosspad-gui/components/ui_toast.h"
#include "hal/hal.h"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/fw/IFwViewService.h"
#ifdef __EMSCRIPTEN__
void fw_view_service_install(void);   // the board's (platform-idf main/fw_view_service.cpp)
#else
#include "fw/PcFirmware.hpp"
#include "fw/PcFwViewService.hpp"
#endif
#include "crosspad-gui/components/boot_splash.h"

#ifdef USE_MIDI
#include "midi/MidiDevices.hpp"
#include "crosspad/protocol/Stm32MessageHandler.hpp"
#include "crosspad/status/CrosspadStatus.hpp"
#endif

#include "crosspad/midi/MidiInputHandler.hpp"

#ifdef USE_BLE
#include "midi/PcBleMidi.hpp"
#include "apps/settings/settings_app.h"
#endif

#ifdef USE_AUDIO
#include "audio/AudioDevices.hpp"
#include "audio/AudioEngine.hpp"
#include "InstanceEnv.hpp"
#include "audio/sampler/PcSamplerPort.hpp"
#include <crosspad-sampler/logic/kit_gate.hpp>
#include "crosspad-gui/components/vu_meter.h"
#include "crosspad/audio/PeakMeter.hpp"
#if __has_include("crosspad-mixer/AudioMixerEngine.hpp")
#include "song/PcSongSounds.hpp"
#define HAS_MIXER 1
#endif
#include <RtAudio.h>
#endif

#include "uart/PcUart.hpp"
#include <ArduinoJson.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

/* ── Constants ────────────────────────────────────────────────────────── */

#define APP_BUTTON_SIZE 64
#define APP_BUTTON_NAME_VISIBLE true

/// Pad animation tick, the board's pad_anim worker period.
static constexpr uint32_t kPadAnimTickMs = 10;

/// The boot worker (see "Boot" below): the LVGL task's priority, so the two
/// share the CPU while the splash plays, and its stack depth -- the code it
/// runs ran on the LVGL task until now.
static constexpr uint32_t    kBootTaskStack    = 8192;
static constexpr UBaseType_t kBootTaskPriority = 1;

/* ── State ────────────────────────────────────────────────────────────── */

/* The app container, by the name the board's gui.h gives it (its views open apps in it). */
lv_obj_t* app_c = nullptr;
static lv_obj_t* s_lcdContainer = nullptr;
static Stm32EmuWindow stm32Emu;
static bool s_lcdOnly = false;

void crosspad_app_set_lcd_only(bool on) { s_lcdOnly = on; }
bool crosspad_app_lcd_only() { return s_lcdOnly; }

static bool s_fullscreen = false;
void crosspad_app_set_fullscreen(bool on) { s_fullscreen = on; if (on) s_lcdOnly = true; }
bool crosspad_app_fullscreen() { return s_fullscreen; }
static bool s_hires = false;
void crosspad_app_set_hires(bool on) { s_hires = on; if (on) s_lcdOnly = true; }
bool crosspad_app_hires() { return s_hires; }
lv_obj_t* crosspad_app_container() { return app_c; }

// Central MIDI router — distributes pad output to USB + BLE + STM32
static crosspad::MidiInputHandler s_midiHandler;

namespace crosspad {
MidiInputHandler& getMidiInputHandler() { return s_midiHandler; }
}

#ifdef USE_MIDI
static crosspad::Stm32MessageHandler stm32Handler;
extern CrosspadStatus status;
#endif

#ifdef USE_BLE
PcBleMidi bleMidi;
#endif

#ifdef USE_AUDIO
#ifdef USE_VIRTUAL_AUDIO
static std::atomic<bool> s_shutdownRan{false};
#endif
#endif

/* ── Virtual USB/UART ─────────────────────────────────────────────────── */

static PcUart pcUart;

/// A window with no frame says how to leave it, the first time there is one.
static void fullscreenHint() {
    if (s_devicePrefs.fullscreenHintShown) return;
    setDevicePrefs([](DevicePreferences& p) { p.fullscreenHintShown = true; });
    saveDevicePrefs();
    ui_toast_show("F11: window    Alt+F4: quit", 5000);
}

bool crosspad_app_fullscreen_4x3() {
    /* Asked before the display is made, so before crosspad_app_init() reads
     * the preferences: read them here the first time. */
    static bool loaded = false;
    std::lock_guard<std::recursive_mutex> lock(s_prefsMutex);
    if (!loaded) { loadDevicePrefs(); loaded = true; }
    return s_devicePrefs.fullscreen4x3;
}

void crosspad_app_set_fullscreen_4x3(bool on) {
    setDevicePrefs([on](DevicePreferences& p) { p.fullscreen4x3 = on; });
    saveDevicePrefs();
#ifndef __EMSCRIPTEN__
    // With --hires the window follows it live (hires/PcHires.cpp).
    if (s_fullscreen && !s_hires) pc_fw::restartSelf();
#endif
}

void crosspad_app_toggle_fullscreen() {
#ifndef __EMSCRIPTEN__
    if (!s_lcdOnly) return;
    if (s_hires) {
        s_fullscreen = !s_fullscreen;
        sdl_hal_hires_fullscreen(lv_display_get_default(), s_fullscreen);
        if (s_fullscreen) fullscreenHint();
        else              ui_toast_dismiss();
        return;
    }
    // The display's resolution is made at the start in this mode.
    pc_fw::restartSelf(s_fullscreen ? "--fullscreen" : "--lcd", s_fullscreen ? "--lcd" : "--fullscreen");
#endif
}

/* ── App Orchestrator setup ───────────────────────────────────────────── */

static void LoadMainScreen(lv_obj_t* parent);

/// Resolve short icon names (e.g. "info.png") to full asset paths.
/// Icons that already contain a path separator are left unchanged.
static std::vector<std::string> s_resolvedIcons;
static const char* pc_icon_resolver(size_t /*index*/, const char* icon) {
    if (!icon || !*icon) return icon;
    // Already a full path?
    if (strchr(icon, '/') || strchr(icon, '\\')) return icon;
    // LVGL symbols (UTF-8 private use area, start with 0xEF)
    if ((unsigned char)icon[0] >= 0xC0) return icon;
    // Prepend asset prefix
    std::string resolved = crosspad_gui::getGuiPlatform().assetPathPrefix();
    resolved += icon;
    s_resolvedIcons.push_back(std::move(resolved));
    return s_resolvedIcons.back().c_str();
}

#ifdef USE_AUDIO
/* What crosspad-sampler's kit gate asks of the simulator. The kit scan runs
 * inside the mount, so there is no "still scanning" here. */
static crosspad_sampler::KitGateHost kit_gate_host() {
    crosspad_sampler::KitGateHost host;
    host.appContainer = []() { return app_c; };
    host.cardPresent  = []() { return !pc_platform_get_sdcard_path().empty(); };
    host.log          = [](const char* line) { printf("[sampler] %s\n", line); };
    host.selectorIcon = "notepick.png";
    return host;
}
#endif

static void InitializeOrchestrator() {
    crosspad_gui::OrchestratorConfig config;
    config.app_factory = crosspad_gui::defaultAppFactory<App>;
    config.icon_resolver = pc_icon_resolver;
#ifdef USE_AUDIO
    // An app that needs a kit and has none gets the kit selector first — the
    // same gate the device puts in front of the sampler.
    config.pre_launch = crosspad_sampler::kit_gate_pre_launch;
#endif
    crosspad_gui::AppOrchestrator::getInstance().init(config);
}

static void LoadMainScreen(lv_obj_t* parent) {
    if (parent == nullptr) parent = lv_screen_active();

    auto& orch = crosspad_gui::AppOrchestrator::getInstance();

    crosspad_gui::MainScreenConfig config;
    config.encoder        = crosspad_gui::getGuiPlatform().getNavigationEncoder();
    config.on_select      = crosspad_gui::AppOrchestrator::onAppSelected;
    config.on_close       = crosspad_gui::AppOrchestrator::onPopupClose;
    config.button_size    = APP_BUTTON_SIZE;
    config.button_spacing = 10;
    config.show_names     = APP_BUTTON_NAME_VISIBLE;
    config.style          = crosspad::CrosspadSettings::getInstance()->launcherStyle;
    config.bg_color       = lv_color_black();
    // REC/DUB/PLAY/STOP live on the transport bar since the mini-daw merge;
    // without it the Sequencer and Arrange cannot take or play anything here.
    // A kit without a top bar (a game) gives its app the whole panel.
    config.transport_bar  = CROSSPAD_FW_TOP_BAR;

#ifdef USE_AUDIO
    // The rebuild below cleans the whole screen, kit-selector overlay
    // included; a launch that was waiting behind that gate must not land on
    // the launcher that replaces it.
    crosspad_sampler::kit_gate_reset();
#endif
    auto result = orch.loadMainScreen(parent, config);
    // Built all the same (its drawer and timers keep working), only not shown.
    if (!CROSSPAD_FW_TOP_BAR && result.status_bar) lv_obj_add_flag(result.status_bar, LV_OBJ_FLAG_HIDDEN);

    app_c    = result.app_container;

    crosspad_app_update_pad_icon();
    printf("[GUI] Main screen loaded with %zu apps\n", orch.getAppInfos().size());
}

/* ── Public API ───────────────────────────────────────────────────────── */

/* ── Boot ──────────────────────────────────────────────────────────────
 *
 * The devices take seconds to come up -- RtAudio opens and enumerates every
 * card, the virtual sinks go through PipeWire or pactl, a saved output pin
 * waits up to 4 s per output for its stream, BLE starts an adapter, the
 * sampler scans the card's kits -- and all of it ran on the LVGL task before
 * its first frame, so the window stayed black until it was over and only then
 * did the splash play. Now the splash is on the panel at once and plays while
 * a worker task brings the devices up; the launcher is built once they are,
 * and the splash leaves when both that and its own sequence are done.
 *
 * The worker is a FreeRTOS task, as the LVGL task is, so everything it calls
 * runs where it always ran. It holds s_bootLock, which the LVGL task takes
 * for each lv_timer_handler() pass while booting, except around the calls
 * that only wait on devices (BootUnlocked): there the splash animates. Under
 * the lock nothing of LVGL, the pads or the platform services moves under the
 * worker's feet -- the splash, the pad tick and a key or click on the device
 * body all run inside lv_timer_handler(). */

static SemaphoreHandle_t  s_bootLock = nullptr;
static std::atomic<bool>  s_devicesUp{false};
static bool               s_booted = false;
static lv_obj_t*          s_splashHolder = nullptr;

/// The worker's lock let go for a scope that only waits on devices.
class BootUnlocked {
public:
    BootUnlocked() { xSemaphoreGive(s_bootLock); }
    ~BootUnlocked() { xSemaphoreTake(s_bootLock, portMAX_DELAY); }
    BootUnlocked(const BootUnlocked&) = delete;
    BootUnlocked& operator=(const BootUnlocked&) = delete;
};

/* Over the LCD's content area, on the top layer: LoadMainScreen() cleans the
 * LCD container, and the splash must outlive that. Not clickable, as the
 * splash itself is not: a click goes to whatever is under it. */
static void boot_splash_begin()
{
    lv_obj_update_layout(s_lcdContainer);
    lv_area_t a;
    lv_obj_get_content_coords(s_lcdContainer, &a);
    s_splashHolder = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_splashHolder);
    lv_obj_set_pos(s_splashHolder, a.x1, a.y1);
    lv_obj_set_size(s_splashHolder, lv_area_get_width(&a), lv_area_get_height(&a));
    lv_obj_remove_flag(s_splashHolder, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    boot_splash_start(s_splashHolder, crosspad::CrosspadSettings::getInstance()->LCDbrightness,
                      nullptr, false);
}

static void boot_devices()
{
#ifdef USE_MIDI
    midi_devices::setup(stm32Emu, stm32Handler);
    { BootUnlocked unlocked; midi_devices::open(); }
    s_midiHandler.setUsbOutput(&midi_devices::usb());
#endif

#ifdef USE_BLE
    // ── BLE MIDI — same pattern as USB MIDI ──
    {
        auto* settings = crosspad::CrosspadSettings::getInstance();
        // Use saved mode from device prefs if available
        if (s_devicePrefs.bleMode <= 1) {
            settings->wireless.bleMidiMode = s_devicePrefs.bleMode;
        }
        auto mode = settings->wireless.bleMidiMode == 0
            ? crosspad::BleMidiMode::Host : crosspad::BleMidiMode::Server;

        bleMidi.setNoteOffset(settings->wireless.bleMidiNoteOffset);
        {
            BootUnlocked unlocked;
            bleMidi.begin(mode);
        }

        // Wire into routing system
        crosspad::getPlatformServices().setBleMidi(&bleMidi);
        s_midiHandler.setBleOutput(&bleMidi);  // Route pad output to BLE

        // Input callbacks — dispatch to LVGL thread via pc_gui::post().
        // RtMidi callbacks run on a separate thread, but PadManager/LED updates
        // touch LVGL which is NOT thread-safe. Must dispatch to the LVGL task.
        // Echo is already filtered by PcBleMidi's anti-loopback ring buffer.
        bleMidi.setHandleNoteOn([](uint8_t channel, uint8_t note, uint8_t velocity) {
            printf("[BLE IN] NoteOn  ch=%u note=%u vel=%u\n", channel + 1, note, velocity);
            ble_settings_log_midi_in(0x90 | channel, note, velocity);

            struct NoteData { uint8_t ch; uint8_t note; uint8_t vel; };
            auto* d = new NoteData{channel, note, velocity};
            pc_gui::post([](void* ud) {
                auto* n = static_cast<NoteData*>(ud);
                auto& pm = crosspad::getPadManager();
                uint8_t padIdx = pm.getPadForMidiNote(n->note);
                if (padIdx < 16)
                    pm.handlePadPress(padIdx, n->vel);
                else
                    pm.handleMidiNoteOn(n->ch, n->note, n->vel);
                delete n;
            }, d);
        });
        bleMidi.setHandleNoteOff([](uint8_t channel, uint8_t note, uint8_t velocity) {
            printf("[BLE IN] NoteOff ch=%u note=%u vel=%u\n", channel + 1, note, velocity);
            ble_settings_log_midi_in(0x80 | channel, note, velocity);

            struct NoteData { uint8_t ch; uint8_t note; };
            auto* d = new NoteData{channel, note};
            pc_gui::post([](void* ud) {
                auto* n = static_cast<NoteData*>(ud);
                auto& pm = crosspad::getPadManager();
                uint8_t padIdx = pm.getPadForMidiNote(n->note);
                if (padIdx < 16)
                    pm.handlePadRelease(padIdx);
                else
                    pm.handleMidiNoteOff(n->ch, n->note);
                delete n;
            }, d);
        });
        bleMidi.setHandleControlChange([](uint8_t channel, uint8_t cc, uint8_t value) {
            printf("[BLE IN] CC      ch=%u cc=%u  val=%u\n", channel + 1, cc, value);
            ble_settings_log_midi_in(0xB0 | channel, cc, value);
        });

        // Connection state → status bar bluetooth icon + persist device address
        // On SimpleBLE's thread; the status bar reads the flag on the LVGL
        // thread, and the preferences are written from there too.
        bleMidi.setOnConnectionChanged([](bool connected, const crosspad::BleMidiDevice& dev) {
            printf("[BLE MIDI] %s: %s (%s)\n",
                   connected ? "Connected" : "Disconnected",
                   dev.name.c_str(), dev.address.c_str());
            struct D { bool connected; std::string address; };
            pc_gui::post([](void* ud) {
                auto* d = static_cast<D*>(ud);
                auto* st = crosspad::getPlatformServices().status;
                if (st) st->bluetoothConnected = d->connected;
                if (d->connected) {
                    setDevicePrefs([&](DevicePreferences& p) { p.bleDevice = d->address; });
                    saveDevicePrefs();
                }
                delete d;
            }, new D{connected, dev.address});
        });
    }
#endif

#ifdef USE_AUDIO
    // ── Audio OUT1/OUT2: the saved pick, or the default ──
    //
    // The preferences hold the pick: a sink (audioOutNPa, the stream created
    // on it), an RtAudio device by name, or nothing (the default). An output
    // that would follow a default that is, or is about to be, CrossPad's own
    // goes to a named real sink instead (openOutput). A fallback is not
    // written back, so the pick returns once it works again (the route watch).
    // One engine rate, whatever the devices run at: the setting the board has
    // for it. Each device and virtual sink converts at its own edge.
#ifdef __EMSCRIPTEN__
    const uint32_t engineRate = 48000;   // the page's AudioContext
#else
    auto* rateSettings = crosspad::CrosspadSettings::getInstance();
    const uint32_t wantedRate = rateSettings ? rateSettings->audioEngine.sampleRate : 0;
    const uint32_t engineRate = crosspad::AudioEngineSettings::isValidSampleRate(wantedRate) ? wantedRate : 48000;
#endif
    { BootUnlocked unlocked; audio_devices::open(engineRate); }

    audio_engine::module().setOutputDevice(0, &audio_devices::outputOf(0));
    audio_engine::module().setOutputDevice(1, &audio_devices::outputOf(1));
    audio_engine::start(engineRate, kit_gate_host());

    { BootUnlocked unlocked; audio_devices::startTap(audio_engine::module(), engineRate); }

    // Save preferences now that we know actual connected device names
    saveDevicePrefs();

    // What the jack panel's dropdowns offer: an enumeration that opens every
    // device, so here rather than on the LVGL thread. CROSSPAD_AUDIO=off opens
    // none, so it offers none.
    if (crosspad_pc::instance::audioEnabled()) {
        BootUnlocked unlocked;
        jack_wiring::listAudioDevices();
    }
#endif
}

static void boot_devices_run()
{
    xSemaphoreTake(s_bootLock, portMAX_DELAY);
    boot_devices();
    xSemaphoreGive(s_bootLock);
    s_devicesUp.store(true);
}

static void boot_devices_task(void*)
{
    boot_devices_run();
    vTaskDelete(nullptr);
}

/// The rest of the boot, on the LVGL thread once the devices are up.
static void boot_finish()
{
#ifdef USE_MIDI
    midi_devices::watch(stm32Emu.getJackPanel());
#endif

    /* Register all apps (auto-generated by cmake/generate_registry.cmake) */
    {
        extern void AppRegistry_InitAll();
        AppRegistry_InitAll();
    }
    crosspad_gui::launcher_register_power_off();

    /* Styles, orchestrator, main screen */
    initStyles();
    InitializeOrchestrator();
    crosspad_gui::AppOrchestrator::getInstance().populateApps(app_c);
#ifdef HAS_MIXER
    // The open song's kit and instrument, now that the orchestrator can say
    // which app is in front.
    crosspad_pc::song_sounds_start();
#endif
    LoadMainScreen(s_lcdContainer);

    /* Wire keyboard shortcuts: Escape→go home, Space/Ctrl→power button
     * (tap = contextual back, hold 0.5 s = quick settings), U→volume overlay.
     * Once there is a launcher to go home to: the splash takes keys while
     * the devices come up, and Escape then rebuilt a launcher whose
     * orchestrator did not exist yet. */
    stm32Emu.getKeyboardCapture().setEscapeCallback(
        CROSSPAD_FW_STANDALONE_APP[0] ? [] { crosspad_gui::powerBack(); } : crosspad_app_go_home);
    stm32Emu.getKeyboardCapture().setPowerCallback(crosspad_gui::powerButtonPress);
    stm32Emu.getKeyboardCapture().setPowerReleaseCallback(crosspad_gui::powerButtonRelease);
    stm32Emu.getKeyboardCapture().setVolumeCallback(crosspad_gui::volume_overlay_toggle);
    stm32Emu.getKeyboardCapture().setFullscreenCallback(crosspad_app_toggle_fullscreen);
    if (s_fullscreen) fullscreenHint();

    /* The board's boot-time decisions, made here as its platform makes them,
     * whatever app the firmware is: pad 16 held through the boot goes back
     * to the main firmware, a trial slot confirms itself. */
#ifndef __EMSCRIPTEN__   /* a twin's slots are the board's (TWIN_FW) */
    if (pc_fw::bootFinished(crosspad::getPadManager().isPadPressed(pc_fw::kRecoveryPad))) return;
#endif

    /* A single-app kit (DOOM) starts into its app; there is no launcher to
     * go back to, Escape is the power click. */
    if (CROSSPAD_FW_STANDALONE_APP[0] && !crosspad_app_start(CROSSPAD_FW_STANDALONE_APP))
        printf("[CrossPad] kit %s: app %s is not registered\n", CROSSPAD_FW_KIT_ID, CROSSPAD_FW_STANDALONE_APP);

    /* ── Auto-check for updates (background) ─────────────────────────── */
#ifdef __EMSCRIPTEN__
    if (false) {   // no GitHub in the browser: the board checks for itself
#else
    if (pc_platform_get_auto_check_updates()) {
#endif
        std::thread([]() {
            PcUpdater updater;
            auto info = updater.checkForUpdate();
            pc_updater_set_cached_check_result(info);
            if (info.updateAvailable)
                printf("[Updater] Update available: v%s\n", info.latestVersion.c_str());
        }).detach();
    }

    jack_wiring::start(stm32Emu);

    printf("[CrossPad] App init complete\n");
}

void crosspad_app_init()
{
#if defined(USE_AUDIO) && defined(USE_VIRTUAL_AUDIO)
    /* Make sure virtual sinks get unloaded whatever the exit path.
       SDL_QUIT, Power off and the updater call crosspad_app_shutdown()
       directly; SIGINT/SIGTERM go through pc_install_shutdown_signals()
       (main()), atexit catches a normal return.
       kill -9 is unrecoverable — sinks will be cleaned up at next launch
       by LinuxPipewireSinks::cleanupStaleSinks(). */
    std::atexit(crosspad_app_shutdown);
#endif

#ifndef __EMSCRIPTEN__
    /* Which slot this binary runs, and that firmware's own settings in place
     * before they are read. */
    pc_fw::boot();
#endif

    /* Platform stubs (event bus, settings, pad manager, GUI) */
    pc_platform_init();

    /* The Firmware views and an app that leaves the firmware (DOOM's Quit)
     * switch through the one service. */
#ifdef __EMSCRIPTEN__
    /* The board's own service, over what the twin answers for its ESP half
     * (src/wasm/twin_*.cpp: TWIN_FW, an idle WiFi link, an updater that
     * leaves the work to the board). */
    fw_view_service_install();
#else
    crosspad_gui::setFwViewService(&pcFwViewService());
#endif

    /* The pads' animations (progress bars, showFrame) and the LED controller
     * advance on this tick, as on the board's pad_anim worker. On the LVGL
     * thread: the pad clicks and the marshalled MIDI input that also drive the
     * LEDs run here too. */
    lv_timer_create([](lv_timer_t*) { crosspad::getPadManager().update(); },
                    kPadAnimTickMs, nullptr);

    /* Register go-home callback for shared Settings UI */
    pc_platform_set_go_home([]() { LoadMainScreen(s_lcdContainer); });

    /* Load saved device preferences */
    loadDevicePrefs();

    /* STM32 emulator window — returns 320x240 LCD container. With --lcd the
     * display is the LCD itself: the GUI takes the active screen as the board's
     * does, and the body is built on a screen never shown (its jacks and card
     * slot are still what the rest of the simulator talks to). */
    s_lcdContainer = s_lcdOnly ? (stm32Emu.init(lv_obj_create(nullptr)), lv_screen_active())
                               : stm32Emu.init();
    /* With no body drawn there is no keyboard button to switch the pad keys
     * on: they play whenever the window has the focus. */
    if (s_lcdOnly) stm32Emu.getKeyboardCapture().setMode(KeyboardCapture::Mode::Focus);

    /* Virtual SD card slot — auto-mount from saved preferences */
#ifdef __EMSCRIPTEN__
    // The page mounts the card (IndexedDB) at /sdcard (crosspad-web-twin web/simtwin.js).
    if (s_devicePrefs.sdcardPath.empty()) s_devicePrefs.sdcardPath = "/sdcard";
#endif
    if (!s_devicePrefs.sdcardPath.empty()) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (fs::exists(s_devicePrefs.sdcardPath, ec)) {
            pc_platform_set_sdcard_path(s_devicePrefs.sdcardPath);
#ifdef USE_AUDIO
            crosspad_pc::sampler_port_set_sdcard(s_devicePrefs.sdcardPath);
#endif
            stm32Emu.getSdCardSlot().setMounted(true, s_devicePrefs.sdcardPath);
            printf("[SDCard] Auto-mounted from saved prefs: %s\n", s_devicePrefs.sdcardPath.c_str());
        } else {
            printf("[SDCard] Saved path no longer exists: %s\n", s_devicePrefs.sdcardPath.c_str());
            setDevicePrefs([&](DevicePreferences& p) { p.sdcardPath.clear(); });
            saveDevicePrefs();
        }
    }

    /* Wire SD card slot mount/unmount callbacks */
    stm32Emu.getSdCardSlot().setOnMount([](const std::string& path) {
        pc_platform_set_sdcard_path(path);
#ifdef USE_AUDIO
        // Kits and samples live on the card; rescanning here is what makes a
        // card mounted mid-session show up in the kit selector.
        crosspad_pc::sampler_port_set_sdcard(path);
#endif
        setDevicePrefs([&](DevicePreferences& p) { p.sdcardPath = path; });
        saveDevicePrefs();
    });
    stm32Emu.getSdCardSlot().setOnUnmount([]() {
        pc_platform_set_sdcard_path("");
#ifdef USE_AUDIO
        crosspad_pc::sampler_port_set_sdcard("");
#endif
        setDevicePrefs([&](DevicePreferences& p) { p.sdcardPath.clear(); });
        saveDevicePrefs();
    });

    /* Overlay layer on lv_layer_top(), exactly over the LCD area. It sat at
     * y = 20 while the panel is drawn at LCD_Y, so every overlay -- the MODE
     * map, dialogs, the kit loader -- landed 38 px high, and one aligned to
     * the panel lost its bottom 38 px to the layer's clip. With --lcd the top
     * layer is the LCD already, as on the board. */
    if (!s_lcdOnly) {
        lv_obj_t* overlayLayer = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(overlayLayer);
        lv_obj_set_pos(overlayLayer, Stm32EmuWindow::LCD_X, Stm32EmuWindow::LCD_Y);
        lv_obj_set_size(overlayLayer, Stm32EmuWindow::LCD_W, Stm32EmuWindow::LCD_H);
        lv_obj_remove_flag(overlayLayer, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
        crosspad_gui::setOverlayParent(overlayLayer);
    }

    /* The board's cold-boot splash, the first thing on the panel: the devices
     * come up behind it, the launcher is built behind it, and it leaves once
     * both are done and it has played. CROSSPAD_NO_SPLASH skips it (the GUI
     * test harness starts at the launcher). */
    if (!std::getenv("CROSSPAD_NO_SPLASH")) boot_splash_begin();

    // Init MidiInputHandler — central routing brain (same pattern as ESP32).
    // Routes pad output to USB + BLE + STM32 based on KeypadSettings flags.
    s_midiHandler.init(crosspad::getPadManager(), crosspad::getEventBus(),
                       crosspad::CrosspadSettings::getInstance());
    crosspad::getPlatformServices().setMidiOutput(&s_midiHandler);

#ifdef USE_MIDI
    // Initialize STM32 message handler
    stm32Handler.init(crosspad::getPadManager(), status);
    /* DAW Control takes host frames through the platform's catalog decoder,
     * as on the board. */
    crosspad::getPlatformServices().stm32MessageHandler = &stm32Handler;
#endif

    s_bootLock = xSemaphoreCreateMutex();
    if (xTaskCreate(boot_devices_task, "boot_dev", kBootTaskStack, nullptr,
                    kBootTaskPriority, nullptr) != pdPASS) {
        printf("[CrossPad] boot worker not created; bringing the devices up here\n");
        boot_devices_run();
    }
}

bool crosspad_app_tick()
{
    if (s_booted) {
        pc_gui::runPosted();
        lv_timer_handler();
        if (s_splashHolder && !boot_splash_active()) {
            lv_obj_delete(s_splashHolder);
            s_splashHolder = nullptr;
            boot_splash_reveal();
        }
        return false;
    }
    xSemaphoreTake(s_bootLock, portMAX_DELAY);
    pc_gui::runPosted();
    lv_timer_handler();
    const bool up = s_devicesUp.load();
    if (up) {
        boot_finish();
        s_booted = true;
    }
    xSemaphoreGive(s_bootLock);
    return up;
}

void crosspad_app_go_home()
{
    LoadMainScreen(s_lcdContainer);
}

/* The app that was in front when the screens were taken down. */
static std::string s_rebuildApp;

void crosspad_app_teardown_ui()
{
    if (!s_booted) return;
    auto* app = crosspad_gui::AppOrchestrator::getInstance().getRunningApp();
    s_rebuildApp = app && app->isStarted() ? app->getName() : "";
    if (!s_rebuildApp.empty()) app->destroyApp();
#ifdef USE_AUDIO
    crosspad_sampler::kit_gate_reset();
#endif
    lv_obj_clean(s_lcdContainer ? s_lcdContainer : lv_screen_active());
}

void crosspad_app_rebuild_ui()
{
    if (!s_booted) return;
    initStyles();
    LoadMainScreen(s_lcdContainer);
    if (!s_rebuildApp.empty()) crosspad_app_start(s_rebuildApp.c_str());
}

void crosspad_app_refresh_apps()
{
    crosspad_gui::AppOrchestrator::getInstance().populateApps(app_c);
    LoadMainScreen(s_lcdContainer);
}

bool crosspad_app_start(const char* name)
{
    for (const auto& app : crosspad_gui::AppOrchestrator::getInstance().getApps()) {
        if (app && crosspad::control::appNameMatches(app->getName(), name)) {
            crosspad_gui::AppOrchestrator::onAppSelected(app.get(), app_c);
            return true;
        }
    }
    return false;
}

void crosspad_app_update_pad_icon()
{
#ifdef CROSSPAD_BOARD_FIRMWARE
    return;   // a simulator's glyph; the board's status bar has none
#endif
    std::string active = crosspad::getPadManager().getActivePadLogic();

    if (active == "MLPiano") {
        crosspad_gui::statusbar_add_icon("pad_logic", LV_SYMBOL_KEYBOARD,
                                          lv_color_hex(0x9966FF),
                                          crosspad_gui::StatusIconSide::Right);
    } else if (active.empty()) {
        crosspad_gui::statusbar_remove_icon("pad_logic");
    } else {
        // Unknown pad logic — show generic icon with name
        crosspad_gui::statusbar_add_icon("pad_logic", LV_SYMBOL_LIST,
                                          lv_color_hex(0xAAAAAA),
                                          crosspad_gui::StatusIconSide::Right);
    }
}

/* ── Audio device accessors & global mixer ────────────────────────────── */

#ifdef USE_AUDIO
PcAudioOutput* pc_platform_get_audio_output(int index)
{
    return index == 0 || index == 1 ? &audio_devices::outputOf(index) : nullptr;
}

#else
PcAudioOutput* pc_platform_get_audio_output(int /*index*/) { return nullptr; }
#endif

/* ── UART accessor ────────────────────────────────────────────────────── */

PcUart& pc_platform_get_uart() { return pcUart; }

/* ── Graceful shutdown ────────────────────────────────────────────────── */

void crosspad_app_shutdown()
{
#if defined(USE_AUDIO) && defined(USE_VIRTUAL_AUDIO)
    bool expected = false;
    if (!s_shutdownRan.compare_exchange_strong(expected, true)) return;
    audio_devices::shutdown(audio_engine::module());
#endif
}
