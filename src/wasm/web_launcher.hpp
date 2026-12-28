#pragma once

/**
 * @file web_launcher.hpp
 * @brief The launcher firmware's home screen (crosspad-gui launcher/launcher_home.h)
 *        in the browser: the kit "launcher" (config/fw_kits/launcher.json).
 *
 * The page is the board here. It passes the firmwares it can start as
 * Module.firmwares, a line each: id, name, version and 1 on the one that ran
 * last, tab-separated. What is chosen goes back through Module.switchFirmware(id),
 * and the page starts that firmware in this one's place (wasm_stop).
 */
namespace web_launcher {

/// In place of the main screen, on @p parent.
void open(struct _lv_obj_t* parent);

} // namespace web_launcher
