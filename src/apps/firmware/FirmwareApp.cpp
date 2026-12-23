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
#include "crosspad-gui/fw/fw_sd_kits.h"

static const crosspad_gui::FwAppHooks kHooks = {};

static lv_obj_t* lv_CreateFirmware(lv_obj_t* parent, App* a) {
    return crosspad_gui::fw_app_create(parent, a, kHooks);
}

REGISTER_APP_PL(Firmware, nullptr, crosspad_gui::resolveAppIcon("ic_update.png"),
                lv_CreateFirmware, crosspad_gui::fw_app_destroy,
                nullptr, nullptr, nullptr, 8, "Firmware")

/* "Load App from SD": the grid's and the list's way to the card's firmware, as
 * on the board. Written out, not REGISTER_APP: the name has spaces. */
static lv_obj_t* lv_CreateSdApp(lv_obj_t* parent, App*) { return fw_sd_app_create(parent); }

void _register_LoadAppFromSD_app() {
    static const crosspad::AppEntry entry = {
        FW_SD_APP_NAME, "sd_app.png", lv_CreateSdApp, fw_sd_app_destroy, 7, nullptr,
        true   // sd_app.png is a black glyph
    };
    crosspad::AppRegistry::getInstance().registerApp(entry);
}

#endif // USE_LVGL
