// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file FirmwareApp.cpp
 * @brief The Firmware app in the simulator: crosspad-gui's app and views
 *        (crosspad-gui/fw/fw_app.h) over PcFwViewService: the virtual
 *        card's packages and the simulator's two slots (fw/PcFirmware.hpp).
 */

#if USE_LVGL

#include "pc_stubs/PcApp.hpp"

#include <crosspad/app/AppRegistrar.hpp>
#include "crosspad-gui/components/app_icon.h"
#include "crosspad-gui/fw/fw_app.h"
#include "crosspad-gui/design/cp_scale.h"
#include "crosspad-gui/fw/fw_sd_kits.h"
#include "crosspad-gui/theme/crosspad_theme.h"
#include "twin/Follow.hpp"

static const crosspad_gui::FwAppHooks kHooks = {};

/* In a view of a CrossPad (--follow): its store, slots and installs are not
 * told, and the simulator's own in their place would be a lie. twin/Control.cpp
 * keeps the touch and the encoder from what is not seen here. */
static lv_obj_t* onTheCrossPad(lv_obj_t* parent) {
    lv_obj_t* page = lv_obj_create(parent);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(page, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(page, CP_S(16), 0);
    lv_obj_set_style_pad_row(page, CP_S(8), 0);
    const auto line = [page](const lv_font_t* font, lv_color_t color, const char* text) {
        lv_obj_t* l = lv_label_create(page);
        lv_label_set_text(l, text);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_set_style_text_color(l, color, 0);
    };
    line(&lv_font_montserrat_18, CROSSPAD_THEME_PRIMARY, "On the CrossPad");
    line(&lv_font_montserrat_12, lv_color_hex(0xB8BEC6),
         "Firmware is chosen, updated and installed on the CrossPad itself: use its screen for this page.\n\n"
         "The power button or MODE leads out of it, here too.");
    return page;
}
static void closePage(lv_obj_t* page) { if (page) lv_obj_delete_async(page); }

static lv_obj_t* lv_CreateFirmware(lv_obj_t* parent, App* a) {
    if (twin_view::active()) return onTheCrossPad(parent);
    return crosspad_gui::fw_app_create(parent, a, kHooks);
}

static void lv_DestroyFirmware(lv_obj_t* app) {
    if (twin_view::active()) closePage(app);
    else crosspad_gui::fw_app_destroy(app);
}

REGISTER_APP_PL(Firmware, nullptr, crosspad_gui::resolveAppIcon("ic_update.png"),
                lv_CreateFirmware, lv_DestroyFirmware,
                nullptr, nullptr, nullptr, 8, "Firmware")

/* "Load App from SD": the grid's and the list's way to the card's firmware, as
 * on the board. Written out, not REGISTER_APP: the name has spaces. */
static lv_obj_t* lv_CreateSdApp(lv_obj_t* parent, App*) {
    return twin_view::active() ? onTheCrossPad(parent) : fw_sd_app_create(parent);
}
static void lv_DestroySdApp(lv_obj_t* app) {
    if (twin_view::active()) closePage(app);
    else fw_sd_app_destroy(app);
}

void _register_LoadAppFromSD_app() {
    static const crosspad::AppEntry entry = {
        FW_SD_APP_NAME, "sd_app.png", lv_CreateSdApp, lv_DestroySdApp, 7, nullptr,
        true   // sd_app.png is a black glyph
    };
    crosspad::AppRegistry::getInstance().registerApp(entry);
}

#endif // USE_LVGL
