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

static const crosspad_gui::FwAppHooks kHooks = {};

static lv_obj_t* lv_CreateFirmware(lv_obj_t* parent, App* a) {
    return crosspad_gui::fw_app_create(parent, a, kHooks);
}

REGISTER_APP_PL(Firmware, nullptr, crosspad_gui::resolveAppIcon("ic_update.png"),
                lv_CreateFirmware, crosspad_gui::fw_app_destroy,
                nullptr, nullptr, nullptr, 8, "Firmware")

#endif // USE_LVGL
