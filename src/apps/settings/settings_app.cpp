#if USE_LVGL

#include "settings_app.h"
#include "crosspad-gui/design/cp_scale.h"
#include "crosspad/app/AppRegistrar.hpp"
#include "crosspad-gui/components/app_icon.h"
#include "crosspad-gui/components/settings_app.h"
#include "crosspad-gui/components/settings_ui.h"
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad/settings/CrosspadSettings.hpp"
#include "pc_stubs/pc_platform.h"
#include "crosspad_app.hpp"
#include "twin/Follow.hpp"
#include "twin/Lockstep.hpp"
#include <cstdio>

#ifdef USE_BLE
#include "midi/PcBleMidi.hpp"
#include "crosspad-gui/components/midi_ble_panel.h"
#include "crosspad/settings/ISettingsUI.hpp"
#include <cstring>
#include <thread>
#include <atomic>
#include <mutex>
#include <string>
extern PcBleMidi bleMidi;
#endif

/* ── PC-specific settings: USB/UART ──────────────────────────────────── */

static bool s_usbAutoconnect = true;

static void onUsbAutoconnectChanged(lv_event_t* e) {
    lv_obj_t* sw = (lv_obj_t*)lv_event_get_target(e);
    s_usbAutoconnect = lv_obj_has_state(sw, LV_STATE_CHECKED);
    pc_platform_set_usb_autoconnect(s_usbAutoconnect);
}

static void cat_build_usb(lv_obj_t* parent, lv_group_t* group) {
    s_usbAutoconnect = pc_platform_get_usb_autoconnect();

    crosspad_gui::settings_section_header(parent, "USB / UART");

    // Auto-connect switch
    lv_obj_t* row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_ver(row, CP_S(2), 0);
    lv_obj_set_style_pad_hor(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* lbl = lv_label_create(row);
    lv_label_set_text(lbl, "Auto-connect CrossPad");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xDDDDDD), 0);
    lv_obj_set_flex_grow(lbl, 1);

    lv_obj_t* sw = lv_switch_create(row);
    lv_obj_set_size(sw, CP_S(40), CP_S(20));
    if (s_usbAutoconnect) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, onUsbAutoconnectChanged, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_group_add_obj(group, sw);

    // Info label
    lv_obj_t* info = lv_label_create(parent);
    lv_label_set_text(info, "Detect CrossPad by USB VID:PID\n(0x303A:0x1001) and auto-connect");
    lv_obj_set_style_text_font(info, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(info, lv_color_hex(0x888888), 0);
    lv_obj_set_width(info, LV_PCT(100));
}

/* ── PC-specific settings: the window ────────────────────────────────── */

static void onForce4x3Changed(lv_event_t* e) {
    lv_obj_t* sw = (lv_obj_t*)lv_event_get_target(e);
    /* A fullscreen run without --hires restarts here and does not return. */
    crosspad_app_set_fullscreen_4x3(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

/// A line of the page: its name, and room at the right for a control.
static lv_obj_t* window_row(lv_obj_t* parent, const char* text) {
    lv_obj_t* row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_ver(row, CP_S(2), 0);
    lv_obj_set_style_pad_hor(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* lbl = lv_label_create(row);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xDDDDDD), 0);
    lv_obj_set_flex_grow(lbl, 1);
    return row;
}

static void cat_build_window(lv_obj_t* parent, lv_group_t* group) {
    crosspad_gui::settings_section_header(parent, "Window");

    if (crosspad_app_lcd_only()) {
        lv_obj_t* full = window_row(parent, "Fullscreen (F11)");
        lv_obj_t* fsw = lv_switch_create(full);
        lv_obj_set_size(fsw, CP_S(40), CP_S(20));
        if (crosspad_app_fullscreen()) lv_obj_add_state(fsw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(fsw, [](lv_event_t*) { crosspad_app_toggle_fullscreen(); },
                            LV_EVENT_VALUE_CHANGED, nullptr);
        lv_group_add_obj(group, fsw);
    }

    lv_obj_t* row = window_row(parent, "Fullscreen: force 4:3");

    lv_obj_t* sw = lv_switch_create(row);
    lv_obj_set_size(sw, CP_S(40), CP_S(20));
    if (crosspad_app_fullscreen_4x3()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, onForce4x3Changed, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_group_add_obj(group, sw);

    lv_obj_t* info = lv_label_create(parent);
    lv_label_set_text(info, crosspad_app_fullscreen()
        ? (crosspad_app_hires() ? "4:3 with bars at the sides instead of 16:9."
                                : "The board's 320x240 instead of 16:9.\nThe simulator restarts to apply it.")
        : "4:3 instead of 16:9 when fullscreen.");
    lv_obj_set_style_text_font(info, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(info, lv_color_hex(0x888888), 0);
    lv_obj_set_width(info, LV_PCT(100));

    if (crosspad_app_hires()) {
        lv_obj_t* brow = window_row(parent, "Board layout 320x240");
        lv_obj_t* bsw = lv_switch_create(brow);
        lv_obj_set_size(bsw, CP_S(40), CP_S(20));
        if (crosspad_app_hires_board()) lv_obj_add_state(bsw, LV_STATE_CHECKED);
        /* Saved here; the hi-res timer takes it up on its next run and builds
         * the screens again at the new size (hires/PcHires.cpp). */
        lv_obj_add_event_cb(bsw, [](lv_event_t* e) {
            crosspad_app_set_hires_board(lv_obj_has_state((lv_obj_t*)lv_event_get_target(e), LV_STATE_CHECKED));
        }, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_group_add_obj(group, bsw);

        lv_obj_t* binfo = lv_label_create(parent);
        lv_label_set_text(binfo, "Every screen laid out as on the CrossPad's 320x240,\n"
                                 "only larger and sharp. Bars round it.");
        lv_obj_set_style_text_font(binfo, &lv_font_montserrat_10, 0);
        lv_obj_set_style_text_color(binfo, lv_color_hex(0x888888), 0);
        lv_obj_set_width(binfo, LV_PCT(100));
    }

#ifndef __EMSCRIPTEN__
    lv_obj_t* view = lv_button_create(parent);
    lv_obj_t* vl = lv_label_create(view);
    lv_label_set_text(vl, LV_SYMBOL_USB "  Show the connected CrossPad");
    lv_obj_set_style_text_font(vl, &lv_font_montserrat_12, 0);
    lv_obj_add_event_cb(view, [](lv_event_t*) { twin_view::open(); }, LV_EVENT_CLICKED, nullptr);
    lv_group_add_obj(group, view);
#endif

    lv_obj_t* quit = lv_button_create(parent);
    lv_obj_t* ql = lv_label_create(quit);
    lv_label_set_text(ql, LV_SYMBOL_POWER "  Quit CrossPad");
    lv_obj_set_style_text_font(ql, &lv_font_montserrat_12, 0);
    lv_obj_add_event_cb(quit, [](lv_event_t*) { crosspad_gui::getGuiPlatform().sendPowerOff(); },
                        LV_EVENT_CLICKED, nullptr);
    lv_group_add_obj(group, quit);
}

/* ── PC-specific settings: Bluetooth MIDI ───────────────────────────── */

/* crosspad-gui's page (midi_ble_panel.h) over SimpleBLE + RtMidi. A connect
 * blocks until the link is up, so it runs on a thread of its own and the
 * State row says "connecting" meanwhile. The stack runs from start-up
 * whatever wireless.enableBLE says, so the page has no Enabled switch here;
 * PcBleMidi does not apply the send transpose, so no Send transpose either.
 * Below the shared rows the simulator adds its own: a receive transpose and
 * a monitor of the last raw message each way. */

#ifdef USE_BLE

static std::atomic<bool> s_bleConnecting{false};

// Last raw MIDI messages (written from the BLE/RtMidi threads, read by the page)
static char s_lastMidiIn[48]  = "---";
static char s_lastMidiOut[48] = "---";
static std::mutex s_midiRawMutex;

/// Called from BLE MIDI input callbacks to record last raw message
void ble_settings_log_midi_in(uint8_t status, uint8_t d1, uint8_t d2) {
    std::lock_guard<std::mutex> lock(s_midiRawMutex);
    snprintf(s_lastMidiIn, sizeof(s_lastMidiIn), "%02X %02X %02X", status, d1, d2);
}

/// Called from BLE MIDI output to record last raw message
void ble_settings_log_midi_out(uint8_t status, uint8_t d1, uint8_t d2) {
    std::lock_guard<std::mutex> lock(s_midiRawMutex);
    snprintf(s_lastMidiOut, sizeof(s_lastMidiOut), "%02X %02X %02X", status, d1, d2);
}

static const char* ble_state_name() {
    if (s_bleConnecting.load()) return "connecting";
    if (bleMidi.isConnected())  return "connected";
    if (bleMidi.isScanning())   return "scanning";
    if (bleMidi.isAdvertising()) return "advertising";
    return "idle";
}

static void ble_set_mode(uint8_t mode) {
    bleMidi.end();
    bleMidi.begin(mode == 0 ? crosspad::BleMidiMode::Host : crosspad::BleMidiMode::Server);
}

static void ble_connect(const std::string& address) {
    s_bleConnecting.store(true);
    std::thread([address]() {
        bleMidi.connectToDevice(address);
        s_bleConnecting.store(false);
    }).detach();
}

/// Receive transpose, whole octaves either way.
static constexpr int8_t kBleRxOffsets[] = {-48, -36, -24, -12, 0, 12, 24, 36, 48};
static constexpr uint8_t kBleRxOffsetCount = sizeof(kBleRxOffsets) / sizeof(kBleRxOffsets[0]);
static constexpr uint8_t kBleRxNoOffset = 4;
static uint8_t s_bleRxIndex = kBleRxNoOffset;

static constexpr uint32_t kBleMonitorMs = 300;
static lv_obj_t* s_bleMidiIn = nullptr;
static lv_obj_t* s_bleMidiOut = nullptr;
static lv_timer_t* s_bleMonitorTimer = nullptr;

static void ble_rx_offset_cb(lv_event_t*) {
    if (s_bleRxIndex >= kBleRxOffsetCount) return;
    auto* s = crosspad::CrosspadSettings::getInstance();
    s->wireless.bleMidiNoteOffset = kBleRxOffsets[s_bleRxIndex];
    bleMidi.setNoteOffset(s->wireless.bleMidiNoteOffset);
    if (auto* ui = crosspad::getSettingsUI()) ui->saveSettings();
}

static void ble_set_if_changed(lv_obj_t* label, const char* text) {
    if (strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

static void ble_monitor_cb(lv_timer_t*) {
    std::lock_guard<std::mutex> lock(s_midiRawMutex);
    ble_set_if_changed(s_bleMidiIn, s_lastMidiIn);
    ble_set_if_changed(s_bleMidiOut, s_lastMidiOut);
}

static void ble_monitor_deleted_cb(lv_event_t*) {
    if (s_bleMonitorTimer) lv_timer_delete(s_bleMonitorTimer);
    s_bleMonitorTimer = nullptr;
    s_bleMidiIn = s_bleMidiOut = nullptr;
}

/// The shared page, then the simulator's rows.
static void ble_build(lv_obj_t* parent, lv_group_t* group) {
    crosspad_gui::midi_ble_settings_build(parent, group);

    const int8_t rx = crosspad::CrosspadSettings::getInstance()->wireless.bleMidiNoteOffset;
    s_bleRxIndex = kBleRxNoOffset;
    for (uint8_t i = 0; i < kBleRxOffsetCount; i++) {
        if (kBleRxOffsets[i] == rx) s_bleRxIndex = i;
    }
    crosspad_gui::settings_row_dropdown(parent, group, "Receive transpose",
        "-48\n-36\n-24\n-12\n0\n+12\n+24\n+36\n+48", &s_bleRxIndex, ble_rx_offset_cb);

    crosspad_gui::settings_section_header(parent, "MIDI monitor");
    s_bleMidiIn = lv_obj_get_child(crosspad_gui::settings_row_info(parent, "In", ""), -1);
    s_bleMidiOut = lv_obj_get_child(crosspad_gui::settings_row_info(parent, "Out", ""), -1);
    lv_obj_add_event_cb(s_bleMidiIn, ble_monitor_deleted_cb, LV_EVENT_DELETE, nullptr);
    ble_monitor_cb(nullptr);
    s_bleMonitorTimer = lv_timer_create(ble_monitor_cb, kBleMonitorMs, nullptr);
}

static void register_ble_category() {
    crosspad_gui::MidiBleCallbacks cb;
    cb.setMode         = ble_set_mode;
    cb.stateName       = ble_state_name;
    cb.connectedDevice = [] { return bleMidi.getConnectedDevice(); };
    cb.scanResults     = [] { return bleMidi.getScanResults(); };
    cb.startScan       = [] { bleMidi.startScan(5000); };
    cb.connect         = ble_connect;
    cb.disconnect      = [] { bleMidi.disconnect(); };
    crosspad_gui::midi_ble_set_callbacks(cb);
    crosspad_gui::settings_ui_add_category({"BLE MIDI", LV_SYMBOL_BLUETOOTH, ble_build});
}

#endif // USE_BLE

static void cat_build_on_board(lv_obj_t* parent, lv_group_t*) {
    crosspad_gui::settings_section_header(parent, "Shown on the CrossPad only");
}

/* ── App create / destroy ────────────────────────────────────────────── */

lv_obj_t * lv_CreateSettings(lv_obj_t * parent, App * a) {
    /* Power-button back: one level up inside Settings, and only when there is
     * a level to pop — from the category list the framework closes the app. */
    if (a) a->setOnBack([](lv_obj_t *) { return crosspad_gui::settings_ui_back(); });

    // Register PC-specific settings categories
    crosspad_gui::settings_ui_clear_extra_categories();
    if (twin::realBoard()) {
        /* The CrossPad's own pages (platform-idf's settings_app.cpp), so that a
         * touch on a row finds the same one here. */
        for (const crosspad_gui::SettingsCategory& c : std::initializer_list<crosspad_gui::SettingsCategory>{
                 {"Motion MIDI", LV_SYMBOL_GPS, cat_build_on_board},
                 {"BLE MIDI", LV_SYMBOL_BLUETOOTH, cat_build_on_board},
                 {"WiFi", LV_SYMBOL_WIFI, cat_build_on_board},
                 {"USB host", LV_SYMBOL_USB, cat_build_on_board},
                 {"Updates", LV_SYMBOL_DOWNLOAD, cat_build_on_board}})
            crosspad_gui::settings_ui_add_category(c);
        if (twin::stmConfig())   // PCB 2.1 on; the board tells no closer than 2.0
            crosspad_gui::settings_ui_add_category({"USB power", LV_SYMBOL_CHARGE, cat_build_on_board});
        return crosspad_gui::settings_app_create(parent, a);
    }
    crosspad_gui::settings_ui_add_category({"Window", LV_SYMBOL_IMAGE, cat_build_window});
    crosspad_gui::settings_ui_add_category({"USB / UART", LV_SYMBOL_USB, cat_build_usb});
#ifdef USE_BLE
    register_ble_category();
#endif

    return crosspad_gui::settings_app_create(parent, a);
}

void lv_DestroySettings(lv_obj_t * obj) {
    crosspad_gui::settings_app_destroy(obj);

    /* The root is this function's to delete — the framework only calls it.
     * Without this the settings tree stayed on screen after any close that is
     * not the Exit button (which rebuilds the main screen and hid the leak):
     * the app was gone, its widgets were not. */
    if (obj) lv_obj_delete_async(obj);
}

// The shared asset set ships settings.png; "gear.png" never existed, which
// is why the Settings tile came up blank.
REGISTER_APP(Settings, nullptr, crosspad_gui::resolveAppIcon("settings.png"),
             lv_CreateSettings, lv_DestroySettings,
             nullptr, nullptr, nullptr, 10)

#endif // USE_LVGL
