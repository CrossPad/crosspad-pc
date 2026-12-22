/**
 * @file PcExePath.hpp
 * @brief Where the running program's file is, and on Windows the others it starts.
 */
#pragma once

#include <string>

/// Full path of this program's executable (UTF-8), empty when the system does
/// not say (the browser). Inside a macOS .app bundle it is the bundle's own
/// Contents/MacOS file, so starting it again starts the bundle.
std::string pc_exe_path();

#ifdef _WIN32
/// The file to start for @p name. One with a path is itself; a bare one ("py",
/// "cmd") is looked for in the system's folders and along PATH's absolute
/// entries only -- never, as CreateProcessW() would, in the current folder or
/// this program's, where a download may have left a file of that name. Empty
/// when there is none.
std::wstring pc_find_program(const std::wstring& name);
#endif
