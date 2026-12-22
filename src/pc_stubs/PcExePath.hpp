/**
 * @file PcExePath.hpp
 * @brief Where the running program's file is.
 */
#pragma once

#include <string>

/// Full path of this program's executable (UTF-8), empty when the system does
/// not say (the browser). Inside a macOS .app bundle it is the bundle's own
/// Contents/MacOS file, so starting it again starts the bundle.
std::string pc_exe_path();
